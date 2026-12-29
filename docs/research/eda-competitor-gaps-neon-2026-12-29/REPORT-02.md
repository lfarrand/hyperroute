# Offline PCB EDA Capability Gaps and Implementation Priorities

## Executive Summary

- **Prioritize engineering contracts, not another router**: KiCad already combines interactive shove/walkaround routing, differential pairs and persistent tuning objects. Given your existing routing and analysis baseline, the incremental opportunity is predictable editing, explicit rule resolution and preservation of design intent—not reimplementing those baseline features. [4][4]
- **Separate stable capability from development evidence**: KiCad **10.0.9** is the stable target; **10.99/v11** is a development/prerelease target. The v11 release candidate and upstream material must not be treated as a stable interoperability contract. Via-stitching zones, expanded APIs and microvia-stack checks belong in a separately versioned compatibility track. [1][2][3]
- **The strongest rules gap is explainability**: KiCad’s `.kicad_dru` supports object predicates, geometry-dependent constraints, severity and exclusions—not merely netclass minima. A local-first competitor should add typed rule authoring, precedence explanations and reviewable waivers rather than only more numeric checks. [4][4][4]
- **LibrePCB supplies the clearest library-model lesson**: Symbol, Component, Package and Device are separate identities, with explicit mappings and project-local library copies. Adopt that separation, but do not mistake UUID consistency for datasheet correctness or a Device for a unique manufacturer part number. [19][19][23][20]
- **Reproducible release orchestration is distinct from file export**: KiCad jobsets and LibrePCB output jobs encode repeatable output configuration and dependencies. Your existing exporters need a pinned release manifest, dependency bundle and independently checked artifact set to close this workflow gap. [9][29]
- **EasyEDA Pro import is a separate engineering project**: Standard JSON compatibility does not cover Pro’s versioned project archives, linked documents and evolving record format. Build generation-specific adapters and a semantic import audit; do not rename the Standard reader or assume one permanent Pro schema. [37][38][42]
- **Factory convenience is not an offline guarantee**: EasyEDA documents BOM price preview and ordering integration, while Pro’s enhanced manufacturing checks are restricted to private deployments. Replicate useful checks with locally versioned process profiles; represent pricing, stock, feeder fees, MOQ and attrition as dated external data. [47][45][46][49]
- **Assembly orientation and semantic ECO are high-value gaps**: Official assembly guidance acknowledges **90°/180°** orientation mismatches; EasyEDA’s ECO documentation warns that some routing changes still need manual repair. Add auditable placement transforms and preview/apply/revert ECO transactions with post-apply connectivity proof. [54][59]

**Scope and interpretation.** This report treats KiCad and LibrePCB as open-source suites and EasyEDA as an accessible mainstream platform, not as an established open-source implementation. “Gap” means a capability worth checking against your stated baseline—not an assertion that your product lacks it. Proposed architectures below are independent designs derived from publicly documented behavior, not copied implementation code. Release status is assessed as of **29 December 2026**.

## KiCad routing, rules and geometry

**Main takeaway: the useful benchmark is a constraint-preserving editing contract, not autorouting feature count.** KiCad’s PCB manual documents three collision modes: **Shove**, **Walk Around**, and **Highlight Collisions**. Shove moves eligible existing geometry; walkaround seeks a path without moving obstacles; highlight mode leaves collision resolution to the operator. Shove/walkaround routing is restricted to horizontal, vertical and 45° geometry. Free-angle routing belongs to Highlight Collisions, not an unrestricted DRC-preserving shove mode. Rounded routing does not mean arbitrary arcs can be shoved or dragged: documented arc-motion limitations remain. “Hug-and-push” should therefore not be presented as a fourth, separately verified native mode. [4][4][4]

For your tool, the incremental implementation is a **previewable edit transaction**: record fixed versus movable objects, selected collision policy, affected region, violated constraints and the exact geometry delta. Commit atomically or restore the original state. Preserve deterministic tie-breaking and expose why a shove stopped. This is distinct from your existing negotiated-congestion router.

Differential pairs use a common net-name base plus positive/negative suffixes. The router uses rule-derived pair spacing and paired layer transitions. Post-route tuning offers **single-track length**, **pair length**, and **pair skew**, represented by persistent serpentine tuning objects. These are not evidence of a complete trombone/sawtooth pattern library, nor unrestricted topology-aware optimization: point-to-point path interpretation and the distinction between coupled and uncoupled pair sections matter. Post-route drag is an interactive editing operation, not proof of automatic global rerouting after arbitrary placement changes. Your higher-value addition would be tuning-object intent that survives edits, with explicit path endpoints, coupling intervals and invalidation diagnostics. [4][4]

### Rules: grammar, coverage and important corrections

The documented v10 language is an S-expression file beginning with `(version 1)`. Each named `rule` has one or more `constraint` clauses and optional `condition`, `layer` and `severity` clauses. Constraints carry their documented argument form—often `min`, `opt`, `max`, but sometimes a Boolean assertion or enumerated option. Rules are resolved in reverse file order; precedence must be understood per applicable constraint, not as an intuitive “most specific wins” system. Conditions refer to objects such as `A` and `B`, properties, functions, arithmetic, comparisons and Boolean operators. Boolean operators share precedence and evaluate left-to-right, so explicit parentheses are important. Dimensions have units independent of display settings. This is a grammar summary, not a substitute for the versioned parser reference. [4]

The v10 constraint inventory is substantial:

| Domain | Documented constraint identifiers |
|---|---|
| Copper and mechanical separation | `clearance`, `physical_clearance`, `edge_clearance`, `courtyard_clearance`, `creepage`, `hole_clearance`, `physical_hole_clearance`, `hole_to_hole`, `silk_clearance` |
| Tracks and connections | `track_width`, `track_angle`, `track_segment_length`, `connection_width`, `length`, `skew`, `diff_pair_gap`, `diff_pair_uncoupled` |
| Holes and vias | `hole_size`, `annular_width`, `via_diameter`, `via_count`, `via_dangling` |
| Zones and thermals | `zone_connection`, `thermal_relief_gap`, `thermal_spoke_width`, `min_resolved_spokes` |
| Mask, paste, text and assertions | `bridged_mask`, `solder_mask_expansion`, `solder_paste_abs_margin`, `solder_paste_rel_margin`, `text_height`, `text_thickness`, `assertion`, `disallow` |

The table is the documented v10 inventory, not a promise that every constraint supports every bound or is enforced interactively. `memberOf` is deprecated in favor of `memberOfGroup`; `memberOfFootprint`, `existsOnLayer` and `intersectsArea` provide additional scoping. I did not establish a v10 `layer_count` constraint. Severity supports **error, warning, ignore and exclusion**; per-violation exclusions are another mechanism and persist across checks. An ignored overriding rule can still affect rule resolution. [4][4][4]

**Local-first recommendation:** use a typed, versioned rule AST; retain readable text; show the winning rule and overridden candidates; separate interactive enforcement from batch-only checks. Store waivers with object identities, rule revision, rationale and validity conditions. Do not silently translate an unsupported imported rule into a weaker one.

Geometry improvements include per-layer padstacks, thermal/zone controls and creepage checks. Embedded ngspice/IBIS simulation is a suite capability, not a reason to duplicate your existing analysis stack. In v11, microvia-stack topology and aspect-ratio checking are moving upstream; published material shows terminology evolving between microvia-specific and hole-aspect-ratio names. Likewise, v11 stitching/guard zones expose Plain, Staggered and Poisson placement, whereas v10 free vias support manual stitching. Neither establishes an arbitrary track-following shield-fence generator. Pin these capabilities to exact builds and test fixtures. [4][4][5][6][7][8]

## KiCad portability, reusable design and APIs

**Main takeaway: KiCad’s release and reuse mechanisms expose several gaps that remain even when every individual export format already exists.** A `.kicad_jobset` separates jobs from output destinations, including folders and archives; it can be run from the GUI or `kicad-cli jobset run`. Jobs cover fabrication, documentation, checks and exchange, including Gerber/drill, IPC-2581, ODB++, GenCAD, position data, schematic/BOM/netlist outputs, 3D exports and external commands. The engineering value is repeatable configuration and coordinated delivery—not the existence of another Gerber writer. [9]

For a deterministic implementation, make release generation a dependency graph. Its manifest should pin the project revision, rule/profile revisions, dependency identities, application/exporter versions, selected board and variant, output options and execution environment. Normalize timestamps, ordering, numeric formatting and archive metadata where byte reproducibility is promised. Treat arbitrary external commands as explicitly non-hermetic unless sandboxed and pinned. KiCad’s jobset mechanism is a useful precedent; the cited documentation does **not** itself establish bit-for-bit reproducibility of every output.

Embedded resources reduce missing-file failures: fonts, datasheets, drawing sheets, simulation resources and 3D assets can travel with the design. Templates establish initial project settings and resources; `.kicad_wks` defines drawing-sheet presentation. These solve different problems. A template is not a dependency lockfile, and a drawing sheet is not a manufacturing release policy. Your local equivalent should bundle dependencies with provenance and licenses, distinguish editable source from generated output, and refuse unresolved resources at release time. [4][10][9][11]

Reuse spans design blocks, repeated hierarchical sheets, multichannel layout application, bus aliases, netclasses and component classes. Blocks can hold schematic and/or PCB content, and layout can be applied to corresponding circuitry. Component classes provide schematic-to-PCB rule scoping. However, reusable blocks and repeated sheets are not sufficient evidence of a parametrically synchronized module with automatic, safe instance ECO. Variants independently influence DNP, BOM, placement and simulation participation. Unconstrained pin/gate swapping should not be confused with library-declared equivalence enforcement. [4][5][4][5][12]

**Incremental reuse gap:** model a block as an interface plus revisioned implementation, with stable instance identity, net-port mapping, parameter schema and a three-way update preview. Detect local instance modifications. Show whether a change affects only placement, logical connectivity, rules, procurement or manufacturing outputs. Reject accidental cross-channel net merging. This adds value beyond your existing variant BOM/CPL support.

The IPC API requires particular version discipline:

| API concern | KiCad 9/10 documented boundary | v11/upstream direction |
|---|---|---|
| Execution | Running GUI; not a standalone headless board library | Headless API server through CLI |
| Scope | PCB-centered API | Schematic and additional editor/library coverage expanding |
| Outputs | Export omissions in the earlier API | Output jobs/export support added |
| Compatibility | SWIG remains relevant to older scripts | SWIG removal requires migration |
| Transactions/events | Commit grouping supports one undo operation; request/reply transport | Do not infer asynchronous event subscriptions from broader coverage |

Official developer documentation distinguishes these generations; the year-end announcement describes expanded v11 coverage. `kicad-python` is the official wrapper, but wrapper availability does not make every editor operation remotely accessible. Transaction grouping is documented; asynchronous server notifications are not part of the documented request/reply design. Current upstream also contains IPC footprint-wizard plumbing, which is not evidence that all historical generator/plugin APIs have identical replacements. [13][14][15][16][3][17]

**Recommendation:** provide capability discovery, schema negotiation, atomic edit commits, cancellation, stable object handles and explicit subscriptions in your own API. Keep headless operation and release jobs first-class. For KiCad integration, maintain separate stable and prerelease adapters and test actual operations rather than trusting a version number alone.

## LibrePCB structured libraries and reproducible projects

**Main takeaway: LibrePCB’s strongest transferable advantage is separation of electrical identity, physical representation and purchasing choice.** The library model distinguishes **Symbol**, **Component**, **Package** and **Device**, with categories for organization. A Symbol is a graphical representation; a Component defines logical signals and their symbol representation; a Package defines physical pads/footprint variants; a Device connects the Component to a Package through explicit signal-to-pad mapping. This avoids making pin-number coincidence the only binding mechanism. [18][19][19]

A crucial correction is that a Device should not be described simply as “the MPN.” Assembly data also contains **Parts**, carrying manufacturer and manufacturer part number, including alternatives. The distinction matters when the same logical/physical binding has several sourcing choices, or when two ordering codes share a footprint but differ electrically or in qualification. The BOM job’s separate manufacturer/MPN and alternative-part columns corroborate this purchasing layer. [20][29]

| Identity layer | Engineering purpose | Clean local-first implementation |
|---|---|---|
| Symbol | Drawing and pin presentation | Revisioned graphic object referencing logical signals |
| Component | Electrical meaning and symbol variants | Immutable signal IDs, electrical types and interface contract |
| Package | Physical pad identity and footprint alternatives | Pad IDs, geometry variants, package dimensions and orientation metadata |
| Device | Component-to-package binding | Explicit, validated signal-to-pad map |
| Part | Orderable manufacturer choice | Manufacturer/MPN, approved alternatives and dated sourcing metadata |

Stable UUIDs make renames safer and references less fragile, but they cannot establish that a pinout matches the datasheet. LibrePCB’s library guidance treats interface-breaking changes as new identities rather than quietly changing existing contracts. This is the valuable invariant: names are presentation; electrical interfaces are identities. It still needs pin-map review, unused-pad checks and package-specific validation. The sources reviewed do not establish current, library-enforced gate/pin-equivalence groups; an older swapping proposal is not proof of shipped support. [21][18][22]

Your distinct opportunity is to combine that identity model with **verified interface evolution**: compare old and new mappings by logical signal and physical pad; classify renames separately from rewires; preserve datasheet revision and review provenance; and require explicit approval for changed electrical meaning. If safe pin/gate swapping is desired, define equivalence classes and constraints separately from UUID identity. Never infer equivalence from equal names or matching pin counts.

LibrePCB stores canonical, versioned text with predictable formatting and separates user-local settings from shared design data. Projects contain copies of the library elements they use, so opening an old project does not depend on the current workspace library. That is a stronger offline reproducibility model than an unresolved library-name reference. Major format transitions require migration; newer major formats are not assumed to be readable by older applications. “Text-based” therefore does not mean schema-free or downgrade-safe. [23][23][23][24]

The **2.1 Project Library Manager** improves visibility into project-used versus workspace library elements and their available versions, while existing update workflows still matter. A project snapshot is not automatically a live upstream link, and a newer library version is not automatically a safe update. For your tool, pin library revisions per project, offer semantic—not only textual—diffs, and permit fully offline approval of an update from a local repository. Include fonts and models in the dependency closure. This complements native KiCad I/O rather than replacing it. [25][25]

## LibrePCB verification, outputs and workflow

**Main takeaway: LibrePCB demonstrates a coherent offline workflow, but not a KiCad-equivalent general-purpose rules DSL or an in-product generator for every package.** The relevant lineage spans **1.x and 2.x**; the retained release evidence identifies **2.1.1**, announced on 12 June 2026, as the current stable release. Version 1.0 already introduced output jobs, CLI workflow and persistent rule-check approvals. Version 2.0 broadened design-rule configuration and introduced reusable manufacturer-oriented design-rule/output-job presets. [26][27][28]

The output system is unusually instructive because it exposes board and assembly-variant selection consistently:

| Job family | Concrete output or behavior | Qualification |
|---|---|---|
| Documentation | PDF/images of schematic or board content | Configured pages/layers rather than a screenshot-only workflow |
| Fabrication | Gerber X2 and Excellon/XNC | Layer-pair drill outputs; configurable PTH/NPTH handling and slot commands |
| Assembly placement | CSV or Gerber X3 | Technology filters, top/bottom selection and variants; X3 adoption varies |
| Electrical test | IPC D-356A | Fabrication test netlist, not proof that all electrical intent is correct |
| Procurement | CSV BOM | Custom attributes and alternative manufacturer parts |
| Mechanical | STEP | Export omits some visual details present in the built-in viewer |
| Packaging | File copy, ZIP archive, project JSON, project archive | Archives can depend on preceding jobs; project archive is `.lppz` |

These are documented job types, not a claim that all factories accept all options. LibrePCB explicitly warns about compatibility choices such as merged drill files and Gerber X3 support. Archive jobs run dependencies and prevent cyclic selection; file-copy jobs can substitute project attributes. Those details illustrate why release orchestration must be a data model rather than a sequence of UI clicks. [29][29][29][29][29][29][29]

For your existing manufacturing exporters, add **profile-conformance validation**: required files, naming collisions, layer/drill coverage, variant population agreement, chosen placement technologies and archive contents. Make the CLI and GUI invoke the same jobs and checks. If dates or other variables are substituted, identify them as controlled build inputs rather than silently claiming identical bytes on every run.

ERC/DRC approvals persist and can be respected by CLI checks. Source examples anchor approvals to structured violation/object information, including UUIDs; they do not justify claiming a universal cryptographic violation-signature scheme. A well-designed local implementation should invalidate a waiver when its objects, relevant geometry, rule parameters or process profile materially change. Preserve rationale and reviewer identity separately from the geometric check result. LibrePCB’s predefined and manufacturer-linked settings should not be overstated as a free-form expression language matching `.kicad_dru`. [30][31][32][28]

Library-generation scripts are available in a separate Python repository. That is useful automation, but not proof of a fully integrated interactive parametric package generator or completed support for every package family. The native GUI, improved tabbed workflow and library manager remain important ergonomic references, and the product explicitly emphasizes offline use. Libraries can be managed locally; downloading/updating them is a separate activity from opening a self-contained project. [33][34][28][26][35]

**Recommendation:** close workflow gaps with a library-review workbench, deterministic generator inputs and outputs, semantic pin-map validation, shared GUI/CLI jobs and change-sensitive approvals. Do not prioritize another autorouter merely because LibrePCB’s workflow differs from yours.

## EasyEDA Pro formats and local import

**Main takeaway: offline Pro import requires a versioned project-graph reconstruction pipeline, not a small extension to Standard JSON support.** Standard and Pro are distinct products with distinct data models. Their own comparison documentation warns about data interoperability; the existing Standard reader should remain a separate adapter. Standard’s saved JSON/shape representation is not the Pro project archive model. Pro’s device concept also combines symbol, footprint, model and attributes differently from LibrePCB’s explicit logical/physical hierarchy. [36][37][36]

The official V1/V2 packaging documentation describes `.epro` as a ZIP archive containing a manifest and document/resource families such as **SYMBOL, FOOTPRINT, INSTANCE, BLOB, SHEET, PCB and POUR**. Example manifests express relationships between schematics, boards, devices, symbols and footprints. Importing only the visible board geometry loses important identity and update information. [38][38]

Later documentation identifies `.epro2` archives, local SQLite-backed `.eprj2` projects and folder/text `.eprj3` storage. The V3+ record model is line-oriented and incremental rather than simply one monolithic Standard JSON object. The current official format changelog records further changes, including ordering/ticket behavior, timestamps, units, coordinate conventions and new primitive fields. Its **2026-12-04** entries make a frozen older V3 description insufficient as the sole parser contract. Do not combine V2 archive structure, an older V3 record description and V4 geometry assumptions into one undocumented hybrid. [40][41][42][42][42]

A clean offline importer should have these stages:

1. **Container detection:** inspect signatures and metadata, not just the extension; enforce archive-size, path and resource limits.
2. **Generation-specific decoding:** select the matching schema and record-resolution rules, including edits/deletions and logical ordering where the generation uses them.
3. **Identity reconstruction:** build document, device, symbol, footprint, instance, net and resource relationships before flattening geometry.
4. **Unit/transform normalization:** retain source coordinates, board-instance transforms, layer mapping and orientation conventions alongside normalized values.
5. **Semantic validation:** check pin/pad mappings, connectivity, holes, copper regions, text, models and unsupported primitives. Recompute derived copper where appropriate and compare it with imported data.
6. **Import audit:** classify exact, approximated, preserved-but-uneditable and rejected content. Never silently discard a rule or manufacture a missing connection.

These are implementation recommendations, not claims that EasyEDA itself exposes this pipeline. Keep a fixture corpus per file-format generation and produce deterministic normalized output plus a loss report. Your existing netlist proof is especially useful here: extend it to report which source relationships were preserved, not just whether the resulting board has a plausible netlist.

Offline behavior also differs by edition. Pro’s desktop documentation explicitly offers **full online, half-offline and full-offline** modes. Standard’s desktop FAQ does not promise full offline operation. This does not prevent your tool from reading locally saved Standard files; it means the source application’s own offline guarantees should not be generalized across editions. Similarly, a local archive importer needs no account or cloud API, but online libraries, live procurement data and ordering remain separate dependencies. [43][44]

**Recommendation:** treat Pro import as a bounded compatibility product with declared format generations and test coverage. Preserve unknown records where safe, refuse unsupported semantic changes, and defer round-trip export until identity and update semantics are demonstrated—not merely until a board renders correctly.

## EasyEDA production, reuse and panelization

**Main takeaway: the transferable value is manufacturing-aware ergonomics, while several attractive claims are restricted, online or less complete than their labels suggest.** Pro’s enhanced manufacturing DRC documentation lists **16 checks** and explicitly restricts the feature to private deployments. The list includes sharp-angle routing, hole-on-pad, exposed track ends, annular rings, neckdowns, shorts, minimum copper, disconnected vias, minimum holes, NPTH-to-copper, mask bridges/openings, negative pad openings and silk clearances/width. This is not evidence that every public Standard/Pro installation includes a comprehensive DFM engine. Nor does that list establish a separately validated acid-trap or stencil-paste process analysis. [45][46]

Implement the useful subset locally as **versioned manufacturing profiles**, with explicit units, geometric definitions, same-net behavior and process assumptions. Keep electrical clearance distinct from manufacturing clearance: same-net mask dams, copper necks and slivers can be manufacturability problems without being shorts. Paste aperture checks should specify area, web and process assumptions rather than inheriting a generic clearance number. Your existing analysis and fab support are the baseline; profile traceability and output-aware validation are the incremental gap.

BOM preview can display unit and total prices, but that is not an offline sourcing oracle. Factory Basic/Extended categories, feeder/loading charges, MOQ and attrition belong to a particular service and date. JLC’s own documentation describes these distinctions and quantity requirements. Use imported, timestamped catalog/profile snapshots for offline estimates, showing what is known, stale or unknown. Do not hardcode a current dollar figure or present an estimate as a quote. Gerber one-click export and factory ordering also should not be conflated with a single independent offline BOM/CPL/Gerber verification preview; the export documentation recommends external Gerber inspection. [47][48][49][50][51][52]

Placement orientation deserves dedicated treatment. Official assembly guidance acknowledges that EDA zero orientations differ and parts can appear **90° or 180°** wrong. Your existing variant CPL exporter does not automatically solve that. Add a versioned transform from footprint origin/orientation to assembly-machine convention, with source provenance, bottom-side mirroring rules, pin-1/polarity evidence and a rendered review. No verified public, versioned universal rotation-offset database was established here. [53][54][49]

Panelization has an important boundary: Standard and Pro automatic panelization primarily repeat the **same board**; distinct boards require manual operations in the documented workflow. Advanced Pro panelization, restricted to private deployment, adds rotation/mirroring and production features such as rails, V-cuts, stamp holes, marks and positioning holes. That does not establish a source-linked heterogeneous panel with composite BOM/CPL identity management. Since you already have panelization, the distinct gap is a panel instance tree retaining source board/revision, transforms, reversible designator remapping and independently verified aggregate assembly coordinates. [55][56][57][58]

ECO and reuse also need semantic safeguards. Pro offers reviewed/grouped schematic-to-PCB changes, yet warns that changed nets and device additions/deletions can require manual trace repair, and some changes cannot be undone. Reuse blocks/layout templates support practical reuse and update previews, but name-based associations and board-only placement can lose intended relationships. Implement stable identities, a three-way change preview, one reversible transaction and post-apply connectivity/variant checks. This is more valuable than duplicating copy/paste reuse. [59][60][61]

Finally, EasyEDA’s generators provide real authoring convenience: datasheet extraction, advanced symbol tables/Excel import, footprint wizards and batch device creation. Extraction works better with text PDFs and still requires correction; the footprint wizard is not proof of complete IPC-7351 land-pattern synthesis. Pin-number/pad-ID checks catch mapping errors, not wrong datasheets. Copper-region stitching and teardrops are documented, but neither establishes unrestricted track-following shield generation. As you already cover advanced vias and teardrops, prioritize a local table-driven library workbench with mapping validation and provenance instead. [62][63][64][65][66][67][68][69]

## Cross-platform priorities and Synthesis

**The strongest product position is an auditable local engineering system, not a longer checklist of routing and simulation features.** Across the three platforms, the recurring differentiation is how intent survives library updates, interactive edits, ECO, format translation and manufacturing release. KiCad is the strongest reference here for expressive rules and interactive editing; LibrePCB for explicit library identities and self-contained projects; EasyEDA for low-friction component/manufacturing workflows, with important edition and cloud qualifications. These are complementary lessons rather than an overall suite ranking. [4][19][23][47]

The following matrix evaluates **incremental work beyond your stated baseline**. Priorities are engineering judgments, not vendor claims or measured implementation estimates.

| Required synthesis dimension | Highest-value incremental capability | Deterministic local-first mechanism | Priority and principal risk |
|---|---|---|---|
| Library/Data Model | Revision-safe logical/physical/purchasing identities | Immutable interfaces; explicit pin maps; pinned project snapshots; semantic library diffs | **P0** if current libraries are name-bound; migration can reveal ambiguous mappings |
| Interactive Editing & Reuse | Safe edit/ECO/block lifecycle | Previewable deltas; stable instances; three-way merge; atomic apply/revert; post-edit proof | **P0** if edits can invalidate proven routes; conflict UX is substantial |
| Rules & Verification | Explainable rule resolution and durable approvals | Typed AST; winning-rule trace; capability classification; change-sensitive waiver records | **P0** for production use; imported rule semantics may not map exactly |
| Manufacturing/DFM/Outputs | A verified release rather than unrelated exports | Versioned process profiles; job dependency graph; bundled inputs; CAM/BOM/CPL consistency gate | **P0**; avoid claiming byte reproducibility without normalized exporters |
| File Formats & Interoperability | Audited EasyEDA Pro compatibility | Generation-specific container/record adapters; identity graph; loss report and fixtures | **P1**, or P0 if Pro migration is commercially essential; format churn is the main risk |
| Manufacturing/DFM/Outputs | Assembly-convention correctness | Audited origin/rotation/mirror transforms and dated sourcing snapshots | **P1**; vendor conventions and stale data remain external risks |
| Interactive Editing & Reuse | Manufacturing-aware heterogeneous panels | Source-linked instances and reversible aggregate designator/CPL mapping | **P1** only if existing panelization lacks semantic linkage |
| Rules & Verification | Upstream KiCad parity | Build-gated adapters and regression fixtures for v11 rules/API/geometry | **P2** until stable contracts settle; prerelease names and behavior can change |

The evidence behind those priorities is concrete: KiCad already has persisted tuning and detailed predicates; LibrePCB already snapshots libraries and coordinates output-job dependencies; EasyEDA documents both manufacturing convenience and ECO/panelization limits. Therefore, merely adding another tuning pattern, exporter or generic panel command would often duplicate capability you already report. [4][4][29][59][55]

Use three acceptance dimensions for each investment:

- **Semantic integrity:** can the system show that logical connectivity, pin mapping, constraints, block interfaces and population intent were preserved? Extend your netlist proof into edit/import/release provenance rather than inventing another connectivity checker.
- **Operational reproducibility:** can another offline workstation regenerate the declared release from a closed dependency bundle, pinned configuration and documented environment? Distinguish reproducible semantics from identical bytes.
- **Human review cost:** can an engineer understand the changed objects, winning rules, imported approximations, waived findings and assembly orientation without manually comparing several files?

For example, an ECO that updates placement but preserves stale trace-net assignments fails semantic integrity; a correct Gerber set paired with another variant’s CPL fails release consistency; a visually correct Pro import with dropped rules fails declared interoperability. These follow directly from documented ECO limitations, variant-aware job behavior and versioned Pro formats. [59][29][42]

**Recommended order:** establish the identity/rule/release contracts first; build semantic ECO and library-update review on them; then add audited Pro import and assembly/panel transforms according to customer demand. Keep v11 experiments behind explicit build gates. Preserve useful unsupported source content, but never label it enforced. The critical product promise should be narrow and testable: **the same declared local inputs produce the same declared engineering result, and every loss of intent is visible before manufacturing release.**

## References

1. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
2. *KiCad Version 11.0.0 Release Candidate 1 Available | KiCad*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available
3. *2026 End of Year Fund Drive: The Year Our Contributors Doubled*. https://www.kicad.org/blog/2026/12/2026-End-of-Year-Fund-Drive-The-Year-Our-Contributors-Doubled
4. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
5. *Schematic Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/eeschema/eeschema.html
6. *PCB Editor | master | English | Documentation | KiCad*. https://docs.kicad.org/master/id/pcbnew/pcbnew.html
7. *KiCad PCB EDA Suite: panel_setup_rules_help_2constraints.h ...*. https://docs.kicad.org/doxygen/panel__setup__rules__help__2constraints_8h_source.html
8. *Post-V10 New Features and Development News - Page 2 - KiCad Official SW Thread - KiCad.info Forums*. https://forum.kicad.info/t/post-v10-new-features-and-development-news/66611?page=2
9. *Table of Contents*. https://docs.kicad.org/10.0/en/kicad/kicad.html
10. *Drawing Sheet Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pl_editor/pl_editor.html
11. *Work Sheet File Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-worksheet
12. *Version 10.0.0 Released*. https://www.kicad.org/blog/2026/03/Version-10.0.0-Released/
13. *For Add-on Developers | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/index.html
14. *KiCad / KiCad Source Code / KiCad API Python Bindings · GitLab*. https://gitlab.com/kicad/code/kicad-python
15. *Board - kicad-python documentation*. https://docs.kicad.org/kicad-python-main/board.html
16. *For KiCad Developers | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-kicad-developers
17. *KiCad/kicad-source-mirror/pcbnew/footprint_wizard.h*. https://github.com/KiCad/kicad-source-mirror/blob/master/pcbnew/footprint_wizard.h
18. *LibrePCB Developers Documentation: Library Specification*. https://developers.librepcb.org/df/d4f/doc_library.html
19. *Library Concept | LibrePCB*. https://librepcb.org/features/library-concept/
20. *(PDF) librepcb-documentation-2.0.1.pdf*. https://download.librepcb.org/releases/2.0.1/librepcb-documentation-2.0.1.pdf
21. *UUID References | LibrePCB Documentation*. https://librepcb.org/docs/user-manual/references
22. *Gate and pin swapping - Improvement Ideas - LibrePCB Discussion*. https://librepcb.discourse.group/t/gate-and-pin-swapping/22
23. *File Format | LibrePCB*. https://librepcb.org/features/file-format/
24. *LibrePCB Developers Documentation: File Format Versioning*. https://developers.librepcb.org/d1/d69/doc_versioning.html
25. *LibrePCB 2.1.0 Released | LibrePCB Blog*. https://librepcb.org/blog/2026-05-19_release_2.1.0/
26. *Create electronics the easy way | LibrePCB*. https://librepcb.org/
27. *LibrePCB 1.0.0 Released | LibrePCB Blog*. http://librepcb.org/blog/2023-09-24_release_1.0.0
28. *LibrePCB 2.0.0 Released | LibrePCB Blog*. https://librepcb.org/blog/2026-01-28_release_2.0.0/
29. *Output Jobs | LibrePCB Documentation*. https://librepcb.org/docs/user-manual/project-editor/output-jobs/
30. *LibrePCB/LibrePCB/tests/cli/open_project/test_run_erc.py*. https://github.com/LibrePCB/LibrePCB/blob/master/tests/cli/open_project/test_run_erc.py
31. *LibrePCB/LibrePCB/tests/cli/open_project/test_run_drc.py*. https://github.com/LibrePCB/LibrePCB/blob/master/tests/cli/open_project/test_run_drc.py
32. *Command "open-project" | LibrePCB Documentation*. https://librepcb.org/docs/cli/open-project
33. *GitHub - LibrePCB/librepcb-parts-generator: A collection of scripts to generate parts for the LibrePCB default library · GitHub*. https://github.com/LibrePCB/librepcb-parts-generator
34. *strategy for QFN packages · Issue #148 · LibrePCB/librepcb-parts-generator · GitHub*. https://github.com/LibrePCB/librepcb-parts-generator/issues/148
35. *Library Management | LibrePCB*. https://librepcb.org/features/library-management/
36. *Introduction | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/introduction/introduction
37. *EasyEDA | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/import-formats/easyeda
38. *easyeda/easyeda-file-format-v2/docs/en/general/project-structure.md*. https://github.com/easyeda/easyeda-file-format-v2/blob/main/docs/en/general/project-structure.md
39. *easyeda/easyeda-file-format-v2/docs/en/examples/index.md*. https://github.com/easyeda/easyeda-file-format-v2/blob/main/docs/en/examples/index.md
40. *GitHub - easyeda/easyeda-file-format: 嘉立创EDA专业版V3的工程文件格式说明；Description of the project file format for EasyEDA Pro V3 · GitHub*. https://github.com/easyeda/easyeda-file-format
41. *EasyEDA Pro File Format | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/format/index
42. *EasyEDA Pro Format Update Log | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/format/formatlog
43. *Desktop Client FAQ | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/faq/client
44. *EasyEDA Desktop CLient | EasyEDA Std User Guide*. http://docs.easyeda.com/en/FAQ/Client
45. *PCB_Dfm class | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/api/reference/pro-api.pcb_dfm.html
46. *DRC规则检查增强 | 嘉立创EDA专业版用户指南*. https://prodocs.easyeda.com/cn/private/enterprise/drc-dfm-rules.html
47. *BOM Preview and Price Calculation | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/schematic/bom-preview-and-price
48. *PCB Assembly FAQs*. https://jlcpcb.com/help/article/pcb-assembly-faqs
49. *PCB Assembly FAQs (Part 2)*. https://jlcpcb.com/help/article/pcb-assembly-faqs-part-2
50. *How to build your own parts library in JLCPCB*. https://jlcpcb.com/help/article/how-to-build-your-own-parts-library-in-jlcpcb
51. *Export PCB Fabrication File (Gerber) | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/pcb/export-pcb-fabrication-file-gerber/index.html
52. *Fabrication FAQ | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/faq/fabrication
53. *Pick & Place File for PCB Assembly*. https://jlcpcb.com/help/article/pick-place-file-for-pcb-assembly
54. *How to Check and Confirm Parts Placement Before Assembly*. https://jlcpcb.com/help/article/how-to-check-and-confirm-parts-placement-before-assembly
55. *Panelize | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/pcb/tools-panelize
56. *Advanced Panelize | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/tools-panelize-advanced
57. *EasyEDA Std PCB FAQ | EasyEDA Std User Guide*. http://docs.easyeda.com/en/FAQ/PCB
58. *TPanelize | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/format/primitives/pcb/panelize
59. *Update PCB/Convert Schematic to PCB | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/schematic/design-update-convert-schematic-to-pcb
60. *Import Changes from Schematic | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/design-import-changes-from-schematic
61. *Update Place and Route From Reuse Template | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/pcb/design-update-place-and-route-from-reuse-template
62. *Datasheet Extract Wizard | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/symbol/tools-datasheet-extract-wizard
63. *Footprint Wizard | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/footprint/side-panel-left-wizard
64. *Advanced Symbol Wizard | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/symbol/tools-advanced-symbol-wizard
65. *footprint Manager | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/schematic/tools-footprint-manager
66. *Create Device | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/device/file-new-device
67. *Copper Region | EasyEDA Pro User Guide*. https://prodocs.easyeda.com/en/pcb/place-copper-region/index.html
68. *Suture Via | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/place-suture-vias
69. *Teardrop | EasyEDA Pro User Guide*. http://prodocs.easyeda.com/en/pcb/tools-teardrop
