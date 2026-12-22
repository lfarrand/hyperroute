# Placemate's Assembly Workflow: Offline Opportunities Beyond PCB Layout

## Executive Summary

**Scope: placemate.io, as of 21 December 2026.** Placemate is Fermium's tool for **hand-assembling an already designed PCB**, not a demonstrated component-placement optimizer, floorplanner or autorouter. Its output is an interactive, offline HTML BOM and assembly guide. The behavior described below is documented or illustrated by the vendor, not independently validated assembly performance. [7][11]

- **Assembly, Not Layout**: The guide highlights existing component locations and records assembly progress. Treat it as evidence for manufacturing handoff and execution features, not algorithms for improving your A* router or analytical placer. [7]
- **Young, Documented Release History**: The changelog runs from **0.1.0 on 21 October 2026** to **1.0.0 on 8 December 2026**. Platform-model and hidden-side fixes identify useful regression cases, but do not establish reliability rates. [12]
- **Local Product, Networked Website**: Fermium says the full product and generated HTML make no network requests. Trial activation, purchasing, website analytics and optional feedback have separate network and retention behavior. Keep these distinct when assessing an offline workflow. [8][9][10]
- **Population Is A Separate Safety Problem**: KiCad 10 variants can override component fields and population, while BOM exclusion is independent of DNP. Add a resolved assembly-population contract rather than assuming a BOM, a position file and a physical build describe the same set. [17]
- **Orientation Requires Evidence**: Placemate documents name-based cathode/plus identification and abstains when identifying names are unavailable. A footprint-relative pin-1 mark is not cathode evidence. Extend your existing polarity checks with provenance and uncertainty, not another independent polarity subsystem. [11]
- **Batch Execution Is Genuinely Different**: The product supports **1-20 boards**, skip/undo and portable progress. A revision-bound, per-physical-board assembly journal would be new relative to your static review and audit-report plans. [7][11]
- **Demo Complexity Is Not A Benchmark**: EuroC is advertised as **104 parts/36 BOM lines/23 models**; Cynthion as **348 parts/63 lines/27 models**, including **208 bottom-side parts**. These describe examples, not time savings, correctness, routing quality or DRC performance. [7]
- **Four Candidates Deserve Experiments**: Prioritize population reconciliation, manufacturing-coordinate conformance, a safe-resume assembly journal, and only then conservative assembly-access sequencing. All four can be designed around local data and deterministic checks; none needs Placemate code, services or assets.

## 1. Fermium's Product And Its Published Release History

The legal maker and seller is **Fermium GmbH, Switzerland**. Its terms identify Placemate as proprietary software. Fermium's corporate website names **Patrick Walther as founder**, but the sources do not attribute Placemate's implementation to him or provide a product-team roster. Individual authors, contributor identities and team size therefore remain unconfirmed. The unrelated student-placement venture described by Ferdia Kenny is not evidence about this product; similarly named services on other domains must not supply its founders or history. [8][14]

The earliest published release entry is **21 October 2026**. That is a documented software-release date, not proof of the first private build, company founding date or a separate public launch event. The latest published entry found by the cutoff is **1.0.0, 8 December 2026**, also the version advertised on the product site. [12][7]

| Date | Release | Documented change and significance |
|---|---|---|
| 21 Oct 2026 | 0.1.0; 0.2.0 | Initial AD26/Altium Develop extension, Windows CLI and offline guided viewer; then configurable prefix ordering and mounting-type classification before plated-hole inference. [12] |
| 22 Oct 2026 | 0.3.0; 0.4.0 | Dense-label/off-screen-arrow improvements, full 3D rotation, horizontal batch scrolling, revised labels and feedback controls. These concern visibility and interaction, not layout optimization. [12] |
| 23 Oct 2026 | 0.5.0 | Build deletion, persistent storage warning, HTML CSP changes and BOM-header fixes. [12] |
| 28 Oct 2026 | 0.6.0 | Cross-phase fuzzy/value-aware search, capacitor/inductor sorting fixes, pin marking and bidirectional highlighting. [12] |
| 4 Nov 2026 | 0.7.0 | Full-feature 30-day trial, one-time online activation or an offline email key. [12] |
| 10 Nov 2026 | 0.8.0 | KiCad 10 integration for Windows, macOS and Linux; unsaved-board extraction, variants, population attributes and STEP-model handling; KiCad API installation setup and CLI commands. [12] |
| 11 and 13 Nov 2026 | 0.8.1; 0.8.2 | Trial-activation fixes; timeout raised from 10 to 30 seconds; countdown/computer-code fixes; stock-model fix for macOS with KiCad 10.0.0-10.0.6. [12] |
| 29 Nov; 6 and 8 Dec 2026 | 0.9.0; 0.9.1; 1.0.0 | First-run tour and tab focus; automatic hidden-side selection; then Fermium code signing for Windows setup, programs, libraries and install scripts. [12] |

Two release cases are particularly relevant. The macOS model fix shows that nominal support for a model format does not eliminate installation/path/version failures. The hidden-side fix shows that selecting the correct part is insufficient if the viewer remains on the wrong board face. Neither entry establishes how frequently the defect occurred or whether every related case is fixed.

**Decision:** use the changelog as a source of adversarial fixtures, not as evidence that Placemate supplies CAD algorithms or measured assembly-quality improvements.

## 2. EDA Support, Local Architecture And File Boundaries

The documented architecture is an **EDA integration plus local generation pipeline**, followed by a self-contained browser artifact. KiCad extraction can include unsaved editor changes. Altium generation reads embedded models from the saved PCB document. Placemate converts STEP geometry to compact meshes and embeds the result with the board and BOM. This is not evidence of a cloud design service. [11][7]

| Interface | Documented support | Important boundary |
|---|---|---|
| KiCad | **10.0 or newer**; Windows 10/11; macOS Apple silicon and Intel; x64 Linux, glibc **2.35+**, including Flatpak. Installer/script enables the KiCad API and installs a PCB Editor action. [11] | A running-editor integration is documented. Do not infer an independent `.kicad_pcb` or `.kicad_pro` parser from that fact. |
| Altium | **Designer 26 and Altium Develop**, 64-bit Windows 10/11. [7][8] | Older Altium-version compatibility is not established by these requirements. |
| Cadence | No Placemate Allegro/OrCAD integration found. | Allegro support in InteractiveHtmlBom belongs to that separate tool, not Placemate. [24] |
| Other EDA | Vendor explicitly says no Eagle, EasyEDA or Fusion 360 file reading. [7] | No documented Specctra DSN integration was found. |
| Viewer | Current Chrome, Edge, Firefox or Safari; **WebGL 2** for 3D. [11] | No independently tested browser/version matrix or minimum browser versions were found. |
| Automation | Windows CLI; macOS/Linux packages do **not** include it. [11] | Cross-platform generation and byte-identical output are not promised. |

The practical distinction is between **extracting design data** and **accepting arbitrary files of a type**. The documented KiCad export is `board.placemate.json`; generation produces HTML. The CLI accepts that board-data JSON, project configuration and optional model caches. Examples expose `build`, `check`, `models warm`, and KiCad export operations. `check` has examples using a pick-and-place CSV and model checking, but the documentation does not specify its complete findings, tolerances or pass/fail contract. [11]

### What Each Input Actually Establishes

- **Schematics and netlists:** schematic pin names are consumed for orientation marks. That does not demonstrate standalone schematic/netlist import, circuit understanding or schematic/board parity checking. [11]
- **BOM:** footprint fields feed grouping and displayed columns; configuration exposes `itemParameter`, `columns` and `aliases`. Arbitrary external-BOM ingestion and its reconciliation semantics are not documented. [11]
- **STEP/3D:** KiCad offset, rotation and scale are claimed to be respected. A referenced VRML model is replaced by a same-name STEP model; a missing model is displayed as a simple body. No dimensional-error or tessellation-fidelity measurements were found. [9]
- **Data sheets, DXF and mechanical constraints:** no documented extraction/import of data-sheet constraints, DXF geometry, enclosure mating constraints or assembly-tool envelopes was found.
- **Outputs:** HTML, exported board-data JSON and progress export are documented. No output of placed/routed native boards, netlists, manufacturing geometry or corrected mechanical designs was found. [11]

The CLI exposes `--tess`, local/shared caches, diagnostic dumps and `--time <iso time>`; the latter defaults to the board-data time. Those are useful automation hooks, but they do not establish deterministic tessellation, stable serialization, operation-count limits or thread-count independence. Implementation languages, rendering libraries, cache invalidation rules, general SDK/API contracts and a published JSON-schema compatibility policy remain undisclosed in the sources examined. [11]

**Decision:** borrow the separation between extraction, an explicit intermediate representation and review output. Do not infer standalone import capabilities, deterministic internals or an open integration SDK.

## 3. Licensing, Activation, Privacy And Portability

The published price is **$25 USD per person, once**, including applicable tax and all future versions. A seat covers both EDA integrations and the Windows CLI, can be installed on the computers that person uses, and is perpetual, non-exclusive and non-transferable. The pricing page offers invoice purchasing from four seats and custom pricing from ten seats. No seat-reassignment procedure was found. [8][3]

Generated HTML may be used without limit and given to other people; viewers do not need seats. This permission is materially different from an open-source license: the software itself may not be copied, changed, sold, rented or distributed except where law permits. The terms do not expressly grant an open-source license for the embedded viewer or a right to relicense its implementation. They also do not resolve third-party board/model rights merely because those assets appear in an export. [8]

| Surface | Network and activation behavior | Published retention or portability |
|---|---|---|
| Full software | Vendor says no account, license key, activation or network requests. [8] | Local generation; no cloud account is required to view output. |
| Generated HTML | Vendor says board, BOM and meshes remain in the file and make no requests. [9] | Copyable artifact; progress can also be exported or embedded in a saved HTML copy. [11] |
| Trial | **30 days**, no card/account advertised. First-use request sends a salted hardware-ID hash and product version; an email-key route exists for offline machines. [6][10] | Server stores trial identifiers/dates and a salted IP hash; entry remains while the trial is offered, with deletion request available. [10] |
| Website/demo | Separate analytics/advertising tags; consent-controlled PostHog session recording. Demo progress/settings use browser local storage. [10] | Session recordings: up to **90 days**. No expiry for demo local storage is specified; clearing website data removes it. |
| Purchase/feedback | Stripe/payment and order processing; optional feedback emails can include technical details. [10] | Order records: **10 years**. Feedback: deleted when no longer needed for its purpose. [10] |

The privacy policy, updated **22 November 2026**, distinguishes website/server functions in Microsoft's East US 2 region from order-data/email storage described as remaining in Switzerland; it also acknowledges overseas processing by providers. Thus neither "all data stays in Switzerland" nor "the offline viewer phones home" follows from the published policy. [10]

The terms, updated **10 November 2026**, warn that the product can contain errors and instruct users to check results, especially unmarked polarity. Liability is generally limited to the purchase price, with stated exceptions. No explicit refund/cancellation policy was found in those terms. [8]

**Decision:** implement the useful concepts independently. Neither the inexpensive license nor permission to share generated files makes Placemate a permissible proprietary dependency for your open-source engine. Keep software licensing, exported-design confidentiality and asset redistribution rights as separate questions.

## 4. Population, Variants And BOM Identity Are The First Safety Boundary

Placemate's generation dialog selects a variant, build quantity and placement order. Its KiCad integration reads footprint fields, footprint type, DNP/BOM exclusions, KiCad 10 variants and schematic pin names. For an Altium variant fitting an alternate, the documentation says the alternate's resolved comment is used. The project variable `PCBANumber` can replace the title. These are useful assembly-context features, but a displayed title/comment is not a documented canonical identity for a physical assembly. [11]

The grouping configuration is particularly important: `itemParameter` selects the parameter used to group BOM lines, with `Part Number` as the example. Display columns, aliases and prefix exclusions are configurable; examples exclude `FID`, `TP`, `MH` and `LOGO`. A public grouping-key schema, collision policy and treatment of missing/conflicting identifiers were not found. [11]

**Concrete case: an alternate resistor in one build variant.** A design can retain the same reference and footprint while changing Value or manufacturer part number. KiCad 10 explicitly permits per-variant symbol-field overrides, including Value, Footprint and MPN. Therefore a checker that carries assembly state by reference alone can confuse two build identities even when the copper is unchanged. That is a proposed failure scenario, not a reported Placemate defect. [17]

The inverse problem is omission. KiCad documents DNP and BOM exclusion as independent controls, and its CLI separately exposes DNP exclusion. In particular, the schematic-BOM option `--include-excluded-from-bom` is documented as deprecated and ineffective in KiCad 10. A manufacturing handoff cannot safely collapse these distinctions into one "not in BOM means not fitted" rule. [17][18]

| Boundary | Documented evidence | Suggested deterministic check, not a verified Placemate feature |
|---|---|---|
| Selected variant | Variant/alternate resolution is used in generation. [11] | Record project, board revision and exact variant identity, plus resolved overrides. |
| BOM row | Grouping parameter, columns and aliases are configurable. [11] | Reject rows mixing incompatible resolved MPN/value/package identities; report missing-key ambiguity. |
| Population | KiCad DNP and BOM exclusion are distinct. [17] | Give every footprint an explicit assembly disposition and reason, including mechanical/manual items. |
| Position-file membership | KiCad separately defines exclusion from position files and BOM files. [20] | Reconcile expected population, BOM rows and position records as separate sets. |
| Unsaved editor changes | KiCad extraction includes unsaved changes. [11] | Bind the build to the exact extracted snapshot, not merely the last saved pathname. |

The documented `check ... --pnp` command is relevant evidence that an external-position comparison belongs in this workflow. However, its existence does not establish that Placemate detects every missing, duplicated, variant-conflicting or side-mismatched record. Its public documentation does not define that contract. [11]

**Decision:** add an explicit resolved-population ledger before adding more assembly visualization. It closes a different gap from schematic parity or optional-part routing: deciding exactly what physical item belongs on each board in this build.

## 5. Guided Assembly, Visibility And Safe Resume

The guide operates on existing placements. It highlights one BOM line in 2D/3D, lets the user activate one board or all boards, marks placement with `Space`, skips a line with `S`, and undoes with `U`, including actions affecting all boards. Individual designators can be skipped; unskipping returns them to open status. Skipped parts return at the end, and completion requires no open part remaining. These are operator-recorded actions, not evidence that the physical part has been verified. [11]

### Assembly Order Is A Rule System, Not Proven Access Planning

The phases are SMD on the first side, SMD on the second side, then THT. Classification gives priority to a `Placemate Phase` override, then supplier mounting-type fields, then plated-lead-hole inference. The documentation explicitly excludes vias, mask-covered holes and thermal vias in exposed pads from the lead-hole test. Prefix order defaults to `C, R, L, F, D, Others, U, J`; alternatives include package size, ICs first, area-by-area and BOM order. No shortest-travel objective, height-aware sequence proof or tool-reach optimization is documented. [11]

Search spans Guide, BOM and Parts, including designator, value, footprint, manufacturer and part number; all words must match, with typo tolerance. Highlighting, zoom, off-screen arrows and transparency of tall parts help locate components. They do not show that a soldering iron, insertion path, inspection line of sight or underside fixture can reach the target after surrounding parts are installed. [11][7]

### Orientation Is Strongest When The Tool Abstains

The docs distinguish semantic polarity from footprint orientation: pad names are checked first, then schematic pin names; without an identifying name, no polarity mark is shown. Libraries can assign a diode cathode to pad 1 or pad 2. A pin-1 indication therefore cannot establish cathode orientation. KiCad's format documentation likewise distinguishes a pad's number from `pinfunction`, the associated schematic pin name. [11][20]

**Concrete case: the dense Cynthion underside.** The vendor's example includes 208 bottom-side parts, while the changelog records a fix that switches the 2D view when selecting a hidden-side part or BOM line. A mixed-side line keeps the current side. This is evidence of navigation behavior, not a published mathematical underside-transform specification. A faithful-looking 3D view can still be insufficient evidence for manufacturing-coordinate correctness. [7][12]

| Possible assembly failure | Documented mitigation | Remaining boundary or proposed safeguard |
|---|---|---|
| Wrong part within a grouped row | Configurable fields and alternate comments. | Validate resolved identity; do not rely on a shared value or reference. |
| Omitted part | Open/skipped tracking; skipped parts return. | Reconcile exclusions and physical population independently. |
| Wrong side/orientation | Side-following, pin/polarity marks and 3D. | Certify coordinate conventions; show unsupported polarity as unknown. |
| Blocked operation | Tall-part transparency aids visibility. | Visibility is not physical access; model operation precedence separately. |
| Stale completion record | Regenerated files recover progress and show changed parts. | Public docs do not define identity matching or invalidation rules. |

Progress is kept in the browser, can be exported, or saved inside an HTML copy. A regenerated file for the same board picks up progress and indicates changed parts; "Start over" creates a new build while keeping the old one available. The documentation does not specify revision equivalence, merge conflicts, physical board serial identity, crash consistency or which changes revoke prior completion. [11]

**Decision:** preserve the useful interaction pattern, but make physical-board identity, semantic invalidation and explicit unknowns part of your own correctness contract. A progress tick must never be treated as a measurement of assembly correctness.

## 6. No Evidence For Placemate Layout Or Routing Methods

The strongest primary evidence consistently describes an interactive BOM and assembly guide. "Placement order" means the order in which a person fits parts at already defined board coordinates. "Area by area" is an assembly-order option, not evidence of interactive floorplanning or component relocation. Likewise, BOM grouping is not functional subcircuit clustering. [7][11]

The requested CAD-method checks divide into three concise negative groups:

| Requested capability family | Finding for placemate.io |
|---|---|
| Electrical/circuit understanding | No documented subcircuit or functional clustering, data-sheet/pinout constraint extraction, decoupling/passive placement, power-tree reasoning, switching-loop optimization, high-speed/differential-pair constraints, or analog/digital isolation. Schematic pin-name use is documented only for assembly orientation. [11] |
| Layout/manufacturing geometry | No documented connector-edge/mating-face placement, courtyard/keepout/enclosure constraint solving, locked anchors, incremental CAD placement, assembly-DFM clearance solver or editable floorplan. Model visualization and mounting-type classification do not establish these capabilities. [9][11] |
| Search/optimization/routing | No documented routability/congestion estimates, ratline-crossing or channel-capacity estimates, multiple layout candidates, layout scoring, trace/via routing or DRC closure. The documented choices concern assembly sequence and UI behavior. [11] |

There is human review: linked BOM/board selection, orientation annotations, searchable part data, 2D/3D viewing and progress controls. There are also explicit rule explanations, such as mounting classification precedence and polarity abstention. No public evidence was found for electrical-design explanations, learned models, generic AI placement, A*, analytical optimization or negotiated congestion inside Placemate. Those algorithms must not be attributed to it merely because they are relevant to your engine. [11]

This boundary also limits possible design feedback. An assembly-population mismatch can justify a report on a board object; a model fallback can justify a confidence warning. Neither implies that Placemate evaluates a hot loop, verifies connector mating or knows whether a copper route is acceptable.

**Decision:** there is no evidenced Placemate routing or floorplanning method to transplant. The useful transfer is a better contract between a finished layout, a manufacturing description and an operator's physical build.

## 7. Demo Evidence And The Useful Open-Tool Comparisons

The site offers two real generated-file examples: the vendor's **EuroC** Altium board and **Cynthion r1.4** from KiCad. The demo identifies Cynthion as a Great Scott Gadgets design under **CERN-OHL-P-2.0**; its hardware repository independently lists that license. That supports sample identity and the stated hardware license, not Placemate's correctness. EuroC's public redistribution license was not found. [7][13][15]

| Public number | Exactly what the vendor labels it | What it does not establish |
|---|---|---|
| EuroC: **104 / 36 / 23** | Parts / BOM lines / 3D models in the example. [7] | Assembly time, yield, model dimensional accuracy, or broad board coverage. |
| Cynthion: **348 / 63 / 27** | Parts / BOM lines / 3D models; **208** parts on the bottom. [7] | A verified count under a published inclusion policy, complete model coverage or successful physical assembly. |
| **8 capacitors** | The illustrated `22uF_10V` BOM line highlighted in 2D/3D. [7] | An eight-part timing test or measured error reduction. |
| **1-20 boards** | Supported batch-quantity range with per-board progress. [7] | Throughput, independent testing at the upper limit, or twenty completed assemblies. |

The page does not define whether its model counts mean unique files, shapes or model types; they should not be converted into a coverage percentage. No public Placemate benchmark suite, timed comparison, assembly-defect study, route-quality result, DRC result, operation-count budget or cross-platform/thread reproducibility result was found. No attributable independent product review, Hacker News discussion, forum evaluation or video transcript was located in the searches described at the end.

### Independent Open Documentation Corrects An Overbroad Comparison

InteractiveHtmlBom's own documentation establishes a self-contained offline BOM, linked component selection/search, configurable grouping/fields and net highlighting when suitable data is included. Its code is MIT-licensed. Its usage documentation includes configurable checkbox columns, grouping fields, DNP-field filtering and variant lists. Thus offline HTML and interactive BOM lookup are not unique Placemate inventions. [16][22]

| Tool/interface | Concrete documented distinction | Relevance to your engine |
|---|---|---|
| Placemate | Guided line-by-line batch assembly, 3D models, skip/undo and regenerated-file progress. [11] | Stateful physical execution is the strongest new direction. |
| InteractiveHtmlBom | Open, offline BOM/board correlation with configurable fields, grouping and net display. [16] | A useful open baseline; a second static BOM viewer would overlap your review/report roadmap. |
| KiCad 10 CLI/file semantics | Separate variant, DNP, BOM/position exclusion and bottom-coordinate controls. [18][20] | A stronger basis for falsifiable conformance tests than vendor screenshots. |

Importantly, InteractiveHtmlBom's compatibility documentation includes **Altium Designer and Cadence Allegro through external scripts producing compatible JSON**. Its usage page specifically links an Altium exporter. This is not native reading of Altium files, but it means "no native Altium parser" must not become "no Altium workflow." The named Altium exporter also states an MIT license. Placemate's alternative/comparison pages are vendor comparisons, not independent evidence about competitors. [24][22][25]

**Decision:** benchmark proposed engine features against explicit semantic fixtures and your own assembly tasks, not these demo counts. Keep tool licensing separate from each sample board and every embedded model's license.

## 8. Priority 1: A Resolved Population And Part-Identity Contract

**Source and demonstrated basis.** Placemate resolves variants, displays alternate comments, groups BOM lines using a configurable parameter, and exposes a position-file check. KiCad independently documents variant field overrides and independent population/exclusion flags. Neither source establishes the comprehensive contract proposed here. [11][17]

**Proposed mechanism.** Before creating an assembly handoff, produce a canonical ledger for every footprint: source object identity, extracted design snapshot, selected variant, resolved value/MPN/package, population disposition, BOM membership, position-file membership, side and exclusion reason. Reconcile the expected physical set against both BOM rows and position records. A deliberate manual/mechanical item remains explicit rather than disappearing because it is not machine-placed.

Group rows only after resolving identity. Missing keys, conflicting alternate fields or a row containing different fitted items should yield a deterministic ambiguity finding, not a guessed merge. Preserve source-field and override provenance so a reviewer can see why a part is fitted, omitted or unresolved.

**Data, benefit and target boards.** Use native footprint UUIDs, project/variant data, schematic-linked fields where available, BOM/position records and an explicit local assembly policy. The expected benefit is preventing wrong-variant parts, silent omissions and false equivalence between a BOM row and a physical item. The strongest targets are configurable products, optional circuitry, alternate sourcing and boards with manually installed mechanical parts. This benefit is a hypothesis, not a measured Placemate result.

**Cost and overlap.** **Medium.** This is new manufacturing-set reconciliation, not another schematic-parity check or optional-part route comparison. It can reuse your object links and local part cache; its report presentation is only an addition to existing audit work.

**Risks.** UUID preservation is not proof of unchanged physical identity; copies/replacements and ambiguous fields require explicit treatment. KiCad describes UUIDs as globally unique identifiers, not a revision-equivalence protocol. Keep unsupported variant cases unresolved. No proprietary code or sample is required; use project-owned fields and self-authored fixtures. [20]

**Cheapest experiment and rejection condition.** Construct small self-authored fixtures with changed alternate MPN/value, DNP toggles, BOM-only exclusions, position-only exclusions, reannotation and colliding grouping keys. Check exact expected ledgers and row membership. **Reject automatic approval if any planted identity/population conflict passes silently, or harmless reannotation changes fitted identity.**

## 9. Priority 2: A Manufacturing-Frame Conformance Certificate

**Source and demonstrated basis.** Placemate documents `check ... --pnp`, but not its tolerance or coordinate contract. KiCad explicitly provides `--bottom-negate-x` for bottom-layer position output, with no effect for Gerber format. Its common file-format documentation separately defines footprint position/layer and model translation, scaling and rotation. These are concrete semantics on which to build tests. [11][18][20]

**Proposed mechanism.** Define a local assembly manifest whose frame is explicit: units, datum, axes, board face, reflection convention, rotation reference and whether a point denotes the footprint origin or another placement reference. Parse only declared external conventions. Compare imported position records to the engine's canonical footprint poses and emit object-linked witnesses for side, angle, location, duplicate or missing-record discrepancies.

Treat model-to-footprint, footprint-to-board and board-to-view transforms as separate compositions. A correct-looking bottom view must not be accepted as proof that machine coordinates are correct. Likewise, do not substitute a model center for the footprint's placement origin without an explicit rule.

**Data, benefit and target boards.** Required data are canonical board poses, side information, declared export/import conventions and optional model transforms. Target double-sided boards, off-origin layouts, unusual footprint rotations and manufacturing exports. The expected benefit is detecting mirrored, double-mirrored, shifted or angle-convention errors that electrical DRC does not express; no universal machine-format compatibility is claimed.

**Cost and overlap.** **Medium.** New cross-artifact conformance, distinct from schematic parity and visual board review. Reuse your deterministic geometry path; do not introduce platform-dependent trigonometry or silently chosen tolerances.

**Risks.** A machine's zero-angle/package conventions may differ from KiCad's; require an explicit adapter contract. Approximate model geometry cannot certify a pickup point. Use numerical semantics and self-authored primitives, not copied Placemate meshes or unlicensed package assets.

**Cheapest experiment and rejection condition.** Use an asymmetric two-sided synthetic board with an off-origin datum, nonzero rotations and model offset/scale. Exercise normal and bottom-negated position conventions and round-trip them to canonical poses. **Reject the adapter on any side/angle sign error, unexplained coordinate discrepancy beyond its declared input precision, or differing canonical result across platforms/thread counts.**

## 10. Priority 3: A Revision-Bound Batch Assembly Journal

**Source and demonstrated basis.** Placemate records assembly across up to 20 boards, supports line/individual skips and undo, exports progress, and resumes it in regenerated files. Its public documentation does not define the semantic equivalence required for that resume. That undocumented boundary, rather than the existence of a progress bar, is the engineering opportunity. [7][11]

**Proposed mechanism.** Add a local append-only journal keyed by physical board identity, build/variant identity and resolved component identity from Priority 1. Record operations with a deterministic sequence number: open, placed, explicitly inspected, skipped and compensating undo. "Inspected" is a proposed new state, not a claimed Placemate feature. A batch action must enumerate the physical boards and parts it affects.

On regeneration, compare normalized semantic records rather than filenames, row numbers or references alone. Transfer completion only when the relevant identity and pose remain compatible under an explicit policy; otherwise reopen the affected operation and show why. Treat a changed MPN, package, side or population as requiring review. Report conflicting imported logs instead of choosing a winner by timestamp.

**Data, benefit and target boards.** Use local snapshot/variant records, stable object links, operator-entered board identifiers and action records. Target prototype batches, interrupted assembly and engineering changes during hand builds. The expected benefit is reducing stale completion and cross-board confusion; the log remains an operator statement, not a sensor-based verification of fitted hardware.

**Cost and overlap.** **Medium.** This is a new stateful execution workflow. Your existing native viewer and offline reports are reusable presentation surfaces, but do not already imply per-physical-board state or safe migration.

**Risks.** Crash durability, accidental board-ID reuse and concurrent edits need explicit behavior. Stable results do not by themselves guarantee atomic persistence on every filesystem. Keep storage local and the schema documented; no proprietary viewer, account or activation mechanism is needed.

**Cheapest experiment and rejection condition.** Replay self-authored batch logs, undo an all-board action, truncate the final record to simulate interrupted writing, and regenerate after reannotation and after a real part/variant change. **Reject if recovery invents completion, a batch action affects the wrong board, or a changed physical identity silently retains approval.**

## 11. Priority 4: Conservative Assembly-Access Sequencing

**Source and demonstrated basis.** Placemate's order is based on phases, prefixes and selectable ordering modes; its 3D transparency exposes visually hidden parts. No documented tool-access solver or height-aware precedence proof was found. The proposed mechanism is therefore independent engineering work, not a reconstruction of Placemate. [11][7]

**Proposed mechanism.** Represent insertion, soldering and inspection as separate operations with conservative local access envelopes. For each installed part, test whether its envelope obstructs another operation. Add a precedence edge when one operation must occur before an obstructing part is installed. Produce a stable topological order, or report a cycle under the stated envelopes. Missing heights or tool data should yield "unknown," not a clearance pass.

Start with 2.5D prisms, explicit tool directions and a declared fixture/support model. Do not initially attempt robot motion planning, deformable tools, solder-process simulation or globally optimal travel. A cycle means no order was found under the supplied conservative model, not that real-world assembly is impossible.

**Concrete target case.** A tall connector installed early may leave a nearby passive visible through a transparent model but physically block the declared soldering approach. The reverse dependency can also occur: another part may obstruct connector insertion. Testing operation envelopes makes that distinction explicit; rendering alone does not.

**Data, benefit and target boards.** Required data are board poses, part outlines/heights, pad access regions, local tool envelopes and fixture assumptions. Start with dense double-sided prototypes, tall connectors, shields and mixed THT/SMD boards. The expected benefit is catching blocked operations before assembly, not improving electrical placement or route length.

**Cost and overlap.** **Large.** Existing screw-access and solder-heat checks overlap the geometry/data layer. The genuinely new part is dependence on the installed set and operation order; static clearance warnings alone would be only an addition to your roadmap.

**Risks.** Simplified bodies create false positives and false confidence; never substitute an undocumented fallback body for certified dimensions. Use user-supplied numbers or self-authored primitives first, avoiding model-license and proprietary STEP-library dependencies.

**Cheapest experiment and rejection condition.** Build synthetic fixtures requiring opposite operation orders, plus a deliberately cyclic case. **Reject if a planted obstruction is missed, unknown dimensions are treated as safe, or the result adds no useful findings beyond existing static access checks on your target boards.** Defer full 3D work until this gate passes.

## 12. Synthesis: Strengthen Handoff Before Optimizing Assembly

The important contrast is not "AI versus deterministic placement." It is **layout correctness versus manufacturing-description correctness versus physical execution**. Placemate demonstrates the usefulness of an execution-oriented artifact; KiCad supplies authoritative field/export semantics; InteractiveHtmlBom provides an open offline baseline. Your engine can connect these layers without acquiring an unevidenced placement method.

| Approach | Mechanism and scope | Principal trade-off | Evidence base and time horizon |
|---|---|---|---|
| Placemate | Local EDA extraction, generated HTML, guided manual assembly and recorded progress. | Convenient handoff, but proprietary implementation and undocumented check/resume contracts. | Vendor docs, demos and short published release history; no independent outcome benchmark found. [11][12] |
| InteractiveHtmlBom | Open offline BOM/board correlation, configurable fields and import workflows. | Open and adaptable; its documented lookup/grouping capabilities do not establish Placemate's full guided batch behavior. | Primary repository/wiki; use as a present baseline, not proof of assembly quality. [16][22][24] |
| KiCad 10 semantics | Explicit variants, population/exclusion controls and export conventions. | Authoritative meanings, but not a certificate that separate manufacturing artifacts agree. | Official versioned documentation; immediate conformance-test basis. [17][18] |
| Proposed engine additions | Canonical population/pose contracts, revision-bound physical-build state and bounded access checks. | More explicit data and conservative unknowns; less apparent automation when evidence is incomplete. | Unimplemented proposals requiring falsification; contracts first, geometry sequencing later. |

Three tensions determine priority. First, **a more faithful image can still describe the wrong variant**: resolve identity before improving rendering. Second, **visibility is not accessibility**: transparency solves a display problem, while sequencing needs operation geometry. Third, **portable progress is not safe progress**: carrying ticks between revisions is useful only if semantic invalidation is trustworthy.

The pin-evidence and model-fallback lessons should be absorbed into existing work. Add source/conflict/unknown annotations to your planned polarity checks and model-coverage indicators to your planned 3D review. Configurable phase overrides and better BOM search are useful small additions, not new strategic capabilities. Reject a duplicate static HTML viewer as a major project when native review and offline object-linked reports are already planned.

Also reject claims of Placemate-derived clustering, floorplanning, routing optimization or cloud/LLM design reasoning; none is supported. Reject automatic population guesses from missing BOM rows, automatic cathode guesses from pad 1, and claims that a shortest travel path or a transparent model proves an assembly sequence safe. [11][17]

For every proposed module, use canonical ordering, explicit tie-breaks and operation-count limits. An exhausted budget must produce an incomplete/unknown finding, never a pass. Keep the initial modules read-only: your **29-board** geometry/DRC regression requirement and cross-platform/thread agreement remain acceptance gates, not Placemate results or substitutes for assembly validation. No experiment proposed here has been performed.

**Decision:** fund the population and coordinate contracts first; add stateful assembly execution next. Investigate dynamic access only after conservative primitives demonstrate incremental value over your existing checks.

## References

All undated pages below are assessed at the requested cutoff, **21 December 2026**. Inline citations identify the particular supporting passages. Vendor pages support product claims; the KiCad/open-project sources support only their own semantics, licenses and features.

1. Placemate product page, undated: `https://placemate.io/`. [7]
2. Placemate documentation, undated: `https://placemate.io/docs/`. [11]
3. Placemate changelog, entries 21 October-8 December 2026: `https://placemate.io/changelog/`. [12]
4. Terms, updated 10 November 2026: `https://placemate.io/terms/`. [8]
5. Privacy, updated 22 November 2026: `https://placemate.io/privacy/`. [10]
6. Pricing, undated: `https://placemate.io/pricing`. [3]
7. KiCad comparison, updated 10 November 2026: `https://placemate.io/interactive-html-bom-kicad/`. [9]
8. Vendor alternative comparison, updated 10 November 2026: `https://placemate.io/interactivehtmlbom-alternative`. [6]
9. Public demo pages, undated: `https://placemate.io/demo/?tool=kicad` and `https://placemate.io/demo/?tool=altium`. Sample credit/license: [13].
10. Fermium corporate site, undated: `https://fermium.ch/`. Founder attribution only: [14].
11. KiCad 10 Schematic Editor documentation: `https://docs.kicad.org/10.0/en/eeschema/eeschema.html`. [17]
12. KiCad 10 CLI documentation: `https://docs.kicad.org/10.0/en/cli/cli.html`. [18]
13. KiCad common S-expression documentation, undated: `https://dev-docs.kicad.org/en/file-formats/sexpr-intro`. [20]
14. InteractiveHtmlBom primary repository/wiki, undated: `https://github.com/openscopeproject/InteractiveHtmlBom`, `https://github.com/openscopeproject/InteractiveHtmlBom/wiki/Usage`, and `https://github.com/openscopeproject/InteractiveHtmlBom/wiki/Compatibility`. [16][22][24]
15. Altium JSON exporter, undated: `https://github.com/zharovdv/InteractiveHTMLBOM4Altium2`. [25]
16. Cynthion hardware repository metadata/README, undated: `https://github.com/greatscottgadgets/cynthion-hardware`. It lists CERN-OHL-P-2.0 and points active development to Codeberg. [15]
17. Excluded same-name student-placement case study, July 2018 milestone: `https://www.ferdiakenny.com/case-study/placemate`.

## Ranked Implementation Decision And Explicit Search Gaps

| Rank | Genuinely new capability | Cost | First deliverable | Clear rejection gate | Recommendation |
|---|---|---|---|---|---|
| **1** | Resolved population/part-identity contract | Medium | Canonical per-footprint ledger plus BOM/position set reconciliation | Any planted identity/exclusion conflict silently passes | **Prototype first** |
| **2** | Manufacturing-frame conformance certificate | Medium | Declared-frame position adapter and object-linked mismatch witnesses | Any unexplained mirror/rotation error or cross-platform divergence | **Prototype alongside 1** |
| **3** | Revision-bound batch assembly journal | Medium | Physical-board IDs, explicit operations and semantic resume invalidation | Changed fitted identity retains approval or recovery invents completion | **Build after identity contract** |
| **4** | Conservative dynamic assembly-access sequencing | Large | Primitive-envelope precedence graph with unknown/cycle reporting | Missed planted obstruction or no value beyond static checks | **Conditional research only** |

These ranks reflect incremental value against your stated roadmap, not measured product superiority. The first three can add substantial handoff/execution safety without changing placement or copper; the fourth requires stronger geometry and process assumptions.

**What I searched for and did not find:**

- **Provenance:** a separate launch announcement predating the first changelog entry; named Placemate programmers/contributors, a product-team roster, public source repository, implementation language/library disclosure, or developer architecture post.
- **Independent discussion:** attributable placemate.io Hacker News or electronics-forum evaluations, independent case studies, controlled comparisons, or a product-specific video/transcript. Searches combined Placemate/placemate.io with Fermium, KiCad, Altium, Hacker News, Reddit, EEVblog, YouTube, review, launch and benchmark. Same-name results were excluded.
- **EDA/file support:** Placemate Cadence/Allegro/OrCAD integration; older-version compatibility beyond stated requirements; standalone KiCad-board/project, schematic, netlist, DSN, data-sheet or DXF import; mechanical-constraint extraction; or placed/routed native-board output.
- **CAD methods:** functional clustering, electrical constraint extraction, floorplanning, locked/incremental placement, congestion/routability/ratline/channel estimates, candidate scoring, power/high-speed isolation reasoning, autorouting or DRC closure.
- **Assembly contracts:** a public BOM-row identity/collision policy; complete alternate/override reconciliation rules; `check` tolerances/findings; a versioned export/progress schema; formal underside transforms; or resume equivalence, conflict and crash-recovery guarantees.
- **Physical assurance:** measured STEP/mesh fidelity, complete model-license/coverage accounting, tool-access or height-aware sequence validation, optimized travel, automatic confirmation of fitted parts, or measured wrong-part/omission/yield improvements.
- **Benchmarks and determinism:** a public benchmark suite, independently verified timings, assembly-quality statistics, routing/DRC results, operation-count limits, or cross-platform/thread reproducibility tests.
- **Commercial/asset details:** an explicit refund/cancellation policy in the examined terms, seat reassignment, an open-source license for Placemate or its embedded viewer, a public EuroC redistribution license, or a blanket license covering all embedded third-party models.

These are limits of the public evidence found by the cutoff, not proof that an unpublished capability or document cannot exist.

## References

1. *Ferdia Kenny*. https://www.ferdiakenny.com/case-study/placemate
2. *Designing and assembling my first PCB | Hacker News*. https://news.ycombinator.com/item?id=48885728
3. *Placemate Pricing: $25 per Seat, Lifetime Licence*. https://placemate.io/pricing
4. *Altium Interactive HTML BOM: 4 Tools Compared | Placemate*. https://placemate.io/interactive-html-bom-altium
5. *BoasTools Alternative for AD26 and Altium Develop*. https://placemate.io/boastools-alternative
6. *InteractiveHtmlBom Alternative for KiCad and Altium*. https://placemate.io/interactivehtmlbom-alternative
7. *Placemate: Interactive HTML BOM for Altium and KiCad*. https://placemate.io/
8. *Terms of Sale and Licence | Placemate*. https://placemate.io/terms/
9. *KiCad Interactive HTML BOM: iBOM vs Placemate | Placemate*. https://placemate.io/interactive-html-bom-kicad/
10. *Privacy Policy | Placemate*. https://placemate.io/privacy/
11. *Placemate Docs: Quick Start, Keys and Configuration*. https://placemate.io/docs/
12. *Placemate Changelog and Release Notes*. https://placemate.io/changelog/
13. *Live Demo: Interactive HTML BOM of a Real PCB | Placemate*. https://placemate.io/demo/?tool=kicad
14. *Electronics & Firmware Development Switzerland | Fermium*. https://fermium.ch/
15. *GitHub - greatscottgadgets/cynthion-hardware: USB test instrument · GitHub*. https://github.com/greatscottgadgets/cynthion-hardware
16. *GitHub - openscopeproject/InteractiveHtmlBom: Interactive HTML BOM generation plugin for KiCad, EasyEDA, Eagle, Fusion360 and Allegro PCB designer · GitHub*. https://github.com/openscopeproject/InteractiveHtmlBom
17. *Table of Contents*. https://docs.kicad.org/10.0/en/eeschema/eeschema.html
18. *Table of Contents*. https://docs.kicad.org/10.0/en/cli/cli.html
19. *Footprint Library File Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-footprint
20. *S-Expression Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-intro
21. *gsg/cynthion-hardware: USB test instrument - Codeberg.org*. https://codeberg.org/gsg/cynthion-hardware
22. *Usage · openscopeproject/InteractiveHtmlBom Wiki · GitHub*. https://github.com/openscopeproject/InteractiveHtmlBom/wiki/Usage
23. *Home · openscopeproject/InteractiveHtmlBom Wiki · GitHub*. https://github.com/openscopeproject/InteractiveHtmlBom/wiki
24. *Compatibility · openscopeproject/InteractiveHtmlBom Wiki · GitHub*. https://github.com/openscopeproject/InteractiveHtmlBom/wiki/Compatibility
25. *GitHub - zharovdv/InteractiveHTMLBOM4Altium2: InteractiveHTMLBOM script for Altium Designer · GitHub*. https://github.com/zharovdv/InteractiveHTMLBOM4Altium2
