# Manufacturing-Aware PCB Routing Without Cloud Dependencies

## Executive Summary

**Assessment date: 22 December 2026.** The most useful next step is a manufacturing-intent layer around the existing router, not another general routing algorithm. Keep manufacturing feasibility, assembly risk, test accessibility and release completeness separate from electrical connectivity.

- **Use Process-Specific Profiles**: Published ICT recommendations commonly prefer **0.100-inch probe pitch**, but disagree on target diameter, component clearance and acceptable component height. These differences reflect fixtures and processes, not interchangeable universal minima -> select a named test-process profile before inserting pads. [31][24]
- **Make Copper Entry Assembly-Aware**: Eurocircuits recommends equal-width connections to both passive-component pads, maintained for **at least 0.25 mm** before changing width -> add a local pad-neck constraint rather than relying only on clearance DRC. [21]
- **Preserve Via-Manufacturing Intent**: IPC-4761 distinguishes **seven protection types**, and recommends filled-and-capped Type VII for via-in-pad -> route against explicit protection intent and export it, rather than treating tenting as an adequate substitute. [23]
- **Separate Access From Fault Coverage**: One accessible location per net is a common ICT objective, but coverage reporting also distinguishes tested, partially tested and untested components -> publish physical-access coverage separately from electrical fault coverage. [13][31]
- **Treat Panels As Placement Constraints**: Eurocircuits recommends a **5 mm panel border** and requires **at least three panel fiducials** in its assembly guidance -> reserve manufacturing edges and registration features before routing. [3][36]
- **Fix Handoff Ambiguity Before Adding Exotic Geometry**: Eurocircuits calls the outline its most common DRC-related issue, even when it looks correct in CAD -> validate outline topology and the exported manufacturing package independently. [43]
- **Optimize Manufacturing Tiers, Not Fictional Per-Via Prices**: PCBWay identifies extra charges below **0.2 mm drill diameter**; Eurocircuits ties classification to pooling and price -> use a versioned, conditional cost model, not a universal coefficient for each via. [19][37]
- **Reuse Existing Work Selectively**: Teardrops, annular-ring audits, sliver checks, thermal reliefs, impedance solving, BOM variants and placement coordinates are already in your plan. The genuinely new opportunities are test-access planning, pad-entry symmetry, process profiles, panel co-design, copper-density analysis and manufacturing-intent exchange.

**Recommendation:** Start with process profiles, a report-only test-access engine and pad-neck-aware routing. Do not make uncalibrated solderability, warpage or cost estimates hard constraints.

## 1. Separate Hard Constraints, Process Preferences And Sign-Off

A single global minimum clearance is not a manufacturing model. JLCPCB's published track/space limits vary with copper weight and layer count; PCBWay distinguishes standard geometry from chargeable drill sizes; OSH Park's KiCad guidance says production uses the selected service's stackup rather than user-provided values. [30][19][28]

### Case study: OSH Park's service stackup overrides CAD intent

OSH Park publishes separate KiCad settings for two-, four- and six-layer services. Its table gives minimum track width and clearance of **6 mil** for two layers and **5 mil** for four and six layers, alongside different annular-ring and via-diameter values. [28]

The important decision is not merely choosing the smallest number. OSH Park explicitly says it disregards user-provided stackup values in production and uses its service stackup. A routed board can therefore satisfy its own CAD settings while encoding the wrong manufacturing assumption. [28] For your engine, service identity and stackup provenance should be first-class inputs, not comments in a fabrication drawing.

I recommend four constraint classes:

| Class | Proposed treatment | Examples |
|---|---|---|
| Electrical and safety constraints | Hard legality; never silently relaxed | KiCad rules, high-voltage spacing, connectivity, declared impedance constraints |
| Selected-process capability | Hard legality for that named service | Copper-weight-dependent track/space, drill and mask limits, allowed via constructions |
| Assembly and test preferences | Ranked objectives with explicit exceptions | Symmetric pad entry, one-sided probing, accessible test pads, fixture supports |
| Release acceptance | Independent checks after serialization | Outline closure, export completeness, variant consistency, manufacturing-intent preservation |

This separation prevents a cost or test-access improvement from silently overriding electrical or high-voltage requirements. It also allows conflicting supplier recommendations to coexist without pretending that one is universally correct.

For determinism, store dimensions as integer database units and costs as scaled integers or rational quantities. Sort candidates by stable board identifiers and coordinates; impose candidate-expansion and optimization-operation budgets; merge parallel results in a fixed order. These are proposed implementation choices, not measured performance claims.

Every profile should record source URL, revision or retrieval date, service, layer count, copper weight, finish, dimensional interpretation, applicability and override provenance. Distinguish **recommended design geometry** from **finished-board acceptance tolerances**. Unknown manufacturing intent should produce an explicit unresolved item, not a guessed default.

**Decision:** Build the profile model before embedding additional supplier-specific numbers in routing code.

## 2. Add Test Access Without Mistaking It For Test Coverage

### What the published ICT dimensions actually establish

The following are process recommendations, not universal IPC requirements. The reviewed Genesys and JJS documents do not expose publication dates; Test Coach identifies its document as **Rev 1.02**, also without a publication date. [13][31][24]

| Source and process | Target size and pitch | Component and edge access | Sides, support and coverage |
|---|---|---|---|
| JJS Manufacturing, ICT | Preferred pad diameter **0.050 inch**; summary minima **0.035 inch bottom**, **0.040 inch top**; preferred pitch **0.100 inch**. [31] | Pad at least **0.125 inch** from edge; component body at least **0.050 inch from pad centre**, preferably **0.100 inch**. [31] | Prefer one side. Typical pusher rods **2 mm**, approximately one per **2 square inches**. Avoid concentrated probe loads. [31] |
| Test Coach, ICT, Rev 1.02 | Preferred target **0.035 inch**; **0.030 inch** acceptable with appropriate tooling. Preferred adjacent 100-mil-probe pitch **0.100 inch**, with **0.085 inch** listed as acceptable. [24] | Edge/tooling clearance **0.125 inch**; component clearances depend on height and measurement convention. [24] | At least one bottom-side target per signal net; separate power/ground multiplicity rules. Push-finger keep-outs and distributed targets reduce concentrated stress. [24] |
| Genesys, ICT | Target greater than **0.035 inch** preferred; greater than **0.028 inch** acceptable; below **0.020 inch** reserved for extreme cases. [13] | Targets **0.125 inch** from edges/breakaways. Probe-side components above **0.250 inch** require special fixture consideration and additional free area. [13] | Prefer one-sided access; at least one location per net, with multiple power/ground accesses and load-dependent requirements. [13] |

Do not average these values. In particular, a centre-to-body clearance must not be copied into an edge-to-edge rule, and a probe-barrel pitch must not be confused with an exposed target diameter.

### Case study: JJS explains why maximal net access is not complete coverage

JJS describes access to each electrical node as the ideal. Where this is unavailable, cluster testing is possible, but programming and test time increase and fault localization becomes weaker. Its reporting distinguishes tested, partially tested and untested components. [31]

That distinction matters for your fine-pitch and BGA boards. Adding a pad can improve physical access without proving that the connected component or failure mode is testable. Conversely, a documented electrical test strategy may cover some circuitry without a dedicated pad on every connection. The router should provide the geometric evidence; it should not invent the test engineer's fault model.

### Proposed local placement algorithm

Use a deterministic **weighted set-cover formulation with a geometric conflict graph**. This is an engineering proposal, not a published benchmark result:

1. Enumerate candidate existing pads, suitable vias and new test-pad locations on exposed copper.
2. Reject candidates violating electrical rules, mask exposure, fixture clearance, height-dependent probe access, edge access or declared no-probe regions.
3. Label each candidate with net, side, available contact geometry and permitted test operations.
4. Select candidates using stable greedy ordering, followed by bounded local exchange or your existing SAT repair machinery.
5. Route new pads only after selection, with explicit stub, loading and high-voltage restrictions.
6. Report uncovered nets and reasons, not just a percentage.

Report at least: nets with eligible physical access; selected accessible targets; power/ground injection and sense coverage; side changes; fixture conflicts; support conflicts; exemptions; and component/fault coverage supplied by a separate test description. A nominal 100% net-access objective does not authorize adding exposed high-voltage copper.

### Flying probe, debug and KiCad

Do **not** apply the ICT table to flying probe. Public material was located for SPEA, Takaya and Seica, but this assessment does not establish a complete, comparable numeric rule profile for their machines. Minimum target, approach direction, surrounding height and supported board orientation must be supplied as machine-specific data. Likewise, the reviewed ICT sources do not establish a universal probe force or safe board-deflection limit.

For boundary scan, reserve connector access and model chain and device-test intent separately from copper access. For Tag-Connect and pogo interfaces, import the exact supplier footprint, alignment holes, paste exclusions and cable/clip keep-outs; do not synthesize a generic footprint from nominal pitch. The located Tag-Connect drawing explicitly prohibits tracks and vias in its shaded keep-out and specifies no solder paste on contact pads; its drawing revision is **12/05/19**, despite the later upload path. [47]

KiCad 10 documents a **Test point** fabrication property for outer-layer SMD and through-hole pads; the documented effect is on Gerber X2 output. The reviewed documentation does not establish an automatic insertion algorithm or fixture-aware coverage report. [27] That is a substantive opportunity for your engine, not something already supplied by ordinary KiCad DRC.

**Decision:** Deliver report-only accessibility analysis first, then automatic insertion under explicit process and electrical constraints.

## 3. Route Copper To Preserve Solderability

### Case study: Eurocircuits' passive-pad guidance is directly executable

Eurocircuits explains tombstoning through unequal wetting and meniscus forces. Different copper connections change heat dissipation, so one pad can wet before the other and lift the component. [21]

Its guidance is unusually suitable for a router: use matching track widths at both pads and retain that width for at least **0.25 mm** before changing it. Where pads connect to larger copper areas, use similar connecting tracks and preserve the neck before reaching the plane. [21] This suggests a local paired-pad routing objective, not a generic board-wide thermal simulation.

A proposed first implementation should compare entry width, number of entries, near-pad connected copper and distance to vias or planes. Treat those as a **screening surrogate**, not a tombstoning probability model. The existing thermal solver and thermal-aware placer do not, by themselves, establish solder-wetting symmetry during reflow.

| Routing-sensitive issue | Evidence-backed rule or distinction | Engine action and overlap |
|---|---|---|
| Unequal passive-pad copper | Match near-pad entry widths and retain them for **0.25 mm**. [21] | New paired-pad constraint; warn on asymmetric plane/via coupling. |
| Via beside an SMD pad | Eurocircuits specifies **0.250 mm pad-edge to via-pad-edge**, plus a soldermask dam. [16] | Add a conditional pad-to-via rule, not merely copper-to-copper clearance. |
| Unfilled via-in-pad | Solder can wick into the hole and leave an inadequate joint. [21][16] | Require explicit protection/assembly intent before using this escape. |
| Large exposed thermal pad | Infineon recommends segmented paste apertures and avoiding direct paste printing over via openings. [42] | Coordinate routing/vias with paste intent; do not automatically regenerate a stencil from copper alone. |
| NSMD versus SMD | Infineon describes different wettable-area definitions and advises against mixing definitions within a footprint. [42] | Preserve component land-pattern intent; do not casually expand copper or mask to gain routing space. |
| BGA escape | Infineon prefers NSMD PCB pads for the covered packages; via-in-pad openings should be closed, with flatness considered. [41] | Use package- and process-specific dog-bone templates, not a universal geometry. |
| Thermal reliefs and starved thermals | Thermal reliefs are already planned in your context. | Extend existing zone checks to actual surviving connections and electrical current needs; do not count another thermal-relief generator as new work. |

The **2022-09-22, Rev 5.00** Infineon general assembly note gives **50-75 um** as a widely used NSMD mask clearance, explicitly dependent on manufacturing tolerances. This is not permission to replace package-specific recommendations with that interval. [42]

Its BGA note, **2020-11-09, Rev 4.0**, likewise directs designers to package-specific pad and aperture recommendations. It discusses stencil thicknesses of **100-150 um** under stated aperture/material conditions, not a universal BGA stencil requirement. [41]

### Via protection must survive export

IPC-4761, **July 2006**, distinguishes the following constructions. [23]

| Type | Construction |
|---|---|
| I | Tented |
| II | Tented and covered |
| III | Plugged |
| IV | Plugged and covered |
| V | Filled |
| VI | Filled and covered |
| VII | Filled and capped |

These are not synonyms. The source recommends Type VII for via-in-pad and warns that protection topography can interfere with component seating or paste application. [23] Store side-specific protection, fill/cap intent and unresolved process requirements. A soldermask tent flag is not evidence that a via is filled, planar or capped.

No reviewed primary evidence establishes a universal **track-entry angle**, a mandatory **45-degree pad-entry rule**, or a single dog-bone dimension valid across BGA packages. IPC-7351, IPC-7093, IPC-7095 and IPC-A-610 should be mapped to their relevant land-pattern, assembly and acceptance roles, but their detailed tables were not established here. Do not fabricate an implementation table from their names or contents pages.

**Decision:** Add pad-neck symmetry and via-wicking prevention now; keep stencil generation and package-specific footprint changes under explicit assembly-process control.

## 4. Improve Yield Without Pretending To Predict The Factory

### Case study: copper balance is a useful warning, not a warpage solver

Multi-CB links asymmetric copper to bow and twist under manufacturing and assembly thermal loads. It recommends distributing copper more uniformly and counterbalancing large copper areas on opposing layers. [26]

However, its suggestion to use gridded copper is qualified where sensitive high-frequency conductors are present. [26] This exposes the trade-off: a manufacturing-driven fill can conflict with an electrical reference plane. Your engine should measure and report density before it is allowed to add copper automatically.

Eurocircuits states bow/twist limits of **0.75% for boards with surface-mount components** and **1.5% for other boards**, assessed on finished products; unusual shapes may need agreement between user and supplier. [1] These are acceptance limits, not a validated formula converting a density map into predicted deformation.

| Topic | What to enforce or report | Relationship to existing work |
|---|---|---|
| Local and opposing-layer copper balance | Deterministic tiled density maps, large discontinuities and opposing-layer asymmetry. No universal density threshold was established. [26] | New analysis; native pours are already planned. |
| Copper thieving and plating distribution | Reserve fabricator-owned panel/coupon regions; make board-level additions opt-in and electrically checked. | New manufacturing-intent boundary, not a replacement for zone filling. |
| Resin starvation | Flag the need for laminate/prepreg and press-process review where the selected profile requires it. A calibrated prediction rule was not established. | Do not claim coverage from the thermal solver. |
| Annular ring and breakout | Use the selected process's design margin and separately declared acceptance class. A complete class-by-class breakout table was not verified. | Already planned annular-ring audit; class handling is an extension. |
| Teardrops, slivers and drill aspect ratio | Preserve current planned checks; apply after pours, smoothing and export. | Already planned, not new capabilities. |
| Routed edge versus V-score | Apply different clearances and account for processing method. | Extension to geometric manufacturing checks. |
| Backdrill | Preserve entry side, stop layers, drill diameter, allowed stub and tolerances. | New process-intent workflow around planned via and impedance work. |
| Impedance coupons | Carry stackup and target requirements plus allocated panel space and supplier agreement. | Extension to the impedance solver, not proof of manufactured impedance. |

Wuerth's **Version 2.0 / April 2023** basic rules give copper-to-contour spacing of **0.23 mm for routed edges** and **0.45 mm for V-scored edges** on the stated **1.60 mm** construction. Eurocircuits instead gives **0.25 mm outer / 0.40 mm inner** for routed boards and **0.45 mm** for scored boards. [5][12] The disagreement is a reason to select a supplier profile, not to declare either figure a universal PCB rule.

### Reject a universal acid-trap prohibition

NextPCB's **October 2022** article both recommends avoiding problematic corners and says improved modern facilities and etchant removal can make traditional acid traps less troublesome. It provides no measured yield improvement. [40]

Therefore, keep acute copper wedges and narrow residual features subject to actual minimum-feature checks, but reject a universal hard ban on right-angle tracks justified solely by historical acid trapping. The evidence does not establish a commercial-yield benefit from introducing curved or any-angle routing for this purpose.

**Decision:** Prioritize density diagnostics, process-specific edge geometry and explicit backdrill intent; leave press-cycle and plating optimization to a supplier-calibrated model.

## 5. Make Panel And Assembly Geometry Visible Before Routing

### Case study: KiKit can express a panel, but its examples are not supplier rules

KiKit is **MIT-licensed** and provides panelization through Python, a CLI and a KiCad GUI. It supports substrate pieces, bridges, mouse bites, V-cuts and automated manufacturing/assembly exports. [2]

Its examples include **0.5 mm mouse-bite drills at 1 mm spacing**, rails and tooling/fiducial features. Those are example parameters, not certified manufacturing minima. [9] Your engine should generate or validate against a selected panel profile, then hand the representation to a pinned, locally installed tool if desired.

Eurocircuits' panel guidance recommends a **5 mm minimum border**, excluding the **2 mm** needed for break routing. It specifies **2 mm between routed PCB profiles** and **7 mm from a PCB to the panel edge** for that method. Its V-cut guidance instead permits zero separation between profiles, with other restrictions, including rectangular boards and a minimum stated thickness. [3]

Those differences change component-overhang, support and copper keep-outs before routing begins. A connector may be legal relative to the finished outline yet collide with a rail or be damaged by the selected separation method. Model finished-board geometry and panel-process geometry separately.

| Placement concern | Proposed representation | Evidence or limitation |
|---|---|---|
| Fiducials | Registration targets, mask opening and exclusion region, tied to board/panel side | Eurocircuits requires at least three panel fiducials and recommends local board fiducials. [36] |
| Tooling holes and support points | Mechanical holes plus fixture access volumes | ICT guidelines explicitly require tooling and support provisions. [13][24] |
| Tabs, mouse bites and V-score | Material-removal geometry plus copper/component/process keep-outs | KiKit supports these constructions; supplier numbers remain external inputs. [2][3] |
| Component overhang | Actual body envelope, assembly sequence and depanelization envelope | No universal overhang clearance was established. |
| Package courtyards and rework | Package-specific courtyard plus a separately declared rework/tool envelope | Avoid one global courtyard number. |
| Wave/selective soldering | Process direction, nozzle/pallet envelope and height-dependent obstruction model | Numeric shadowing and spacing profiles were not established here. |
| Pick-and-place and reflow | Variant-specific body, height, side and process exclusions | Extend, rather than duplicate, planned coordinate and tool-access checks. |

The public IPC-hosted Tom Hausherr paper on a **1608 / EIA 0603** component illustrates why generic courtyard numbers are unsafe. It gives **0.25 mm courtyard excess** for its example and **0.15 mm** for smaller chip components; it does not establish a complete package-class A/B/C courtyard table. [39] Its discussion of least/nominal/most land patterns must not be relabelled as a universal courtyard-spacing matrix. [39]

No additional open panelizer with equally established functionality and licence was validated in this assessment. Do not turn that evidence limit into a claim that KiKit is the only available tool.

**Decision:** Add panel-aware constraints to placement now, but postpone autonomous process-specific reorientation until the assembler profile supplies the relevant geometry.

## 6. Public Capability Data: Useful Sources, Not A Unified Open Dataset

**Date convention:** Unless a revision is stated below, the source is undated in the reviewed material and was assessed on **22 December 2026**. Public accessibility is not an open redistribution licence. A missing parameter below means it was not established from that source, not that the manufacturer cannot provide it.

### Profiles with directly useful rule and stackup evidence

| Provider and public URL | Date and format | Parameters actually established | Licence/terms and important omissions |
|---|---|---|---|
| JLCPCB: https://jlcpcb.com/capabilities/pcb-capabilities?from=blog | Undated; structured HTML tables | Copper-weight/layer-dependent track and space; drill; annular ring; mask bridge; silk clearance; castellations; edge plating; impedance tolerance. Examples: **1 oz, 2-layer 0.10/0.10 mm**; **2 oz, 2-layer 0.16/0.16 mm**. [30] | No open data licence or versioned JSON/DRU feed established. The capability page is not a price schedule. |
| PCBWay: https://www.pcbway.com/capabilities.html | Undated; HTML table | Track/space with copper conditions; drill; annular ring; mask; silk; castellations; impedance tolerance. Standard track/space **0.1/0.1 mm**; stated ring **0.15 mm**. [19] | No open data licence established. Edge-plating rules and a full price model were not established from this page. |
| OSH Park: http://docs.oshpark.com/design-tools/kicad/kicad-design-rules | Undated; structured setup table | Separate 2/4/6-layer track/space, annular ring, via diameter, drill, silk and mask setup. Service-specific stackup applies. [28] | No redistribution licence established from the reviewed page. Castellations, edge plating and price breaks are not established by this setup table. |
| AISLER: https://community.aisler.net/t/2-layer-1-6mm-35-m-enig-design-rules/3732 and https://github.com/AislerHQ/aisler-support | Rule page updated **7 July 2025**; HTML plus official support repository | For the named 35 um ENIG construction: **125 um** track/space; distinct PTH/via drill and ring rules; **100 um** mask dam; **150 um** silk width; castellations. [29] | The support repository is the official artefact source. Exact KiCad file contents and redistribution terms were not established from its root listing; the README refers to a licence file. Do not label the downloaded rules AGPL-compatible without checking it. [7] |
| Eurocircuits: https://www.eurocircuits.com/technical-guidelines/pcb-design-guidelines/classification | Classification image dated **May 2024**; HTML/image table | Copper-thickness-dependent outer/inner track and isolation classes; drill-tool class; inner/outer annular rings; pooling/price implications. [37] | Site terms apply; no open data licence established. This classification source does not supply every mask, silk, castellation, edge-plating or impedance parameter. [37] |
| Wuerth: https://www.we-online.com/files/pdf1/basic-design-rules-0423-cbt-en.pdf and https://www.we-online.com/en/products/printed-circuit-boards/basic/stackups-altium-designer | Rules **April 2023**; PDF plus downloadable Altium `.stackup` files | Rules cover copper structures, drills, mask, markings and edge plating; separate stackup files carry layer/material/copper construction. [5][14] | No open redistribution licence established; offers described as non-binding. Stackup files are not a complete capability or price profile. [14] |
| Multi-CB: http://www.multi-circuit-boards.eu/en/pcb-design-aid/design-parameters.html | Undated; HTML table with design-rule download | Stated **35 um** example: standard **100/100 um** track/space, special **75/75 um**; via/hole/ring/aspect-ratio, milling/scoring and mask parameters. [10] | No licence established from the page. Silk, castellations, edge plating, impedance stackup and price are not established by this table. |

These are enough to build a small, curated offline profile library. They are not enough to claim a current, comprehensive, automatically synchronized capability database.

### Additional service profiles

The following source-specific findings preserve the published distinctions and omissions rather than projecting one supplier's table onto another.

Official source: Elecrow's Regular Custom PCB Specification FAQ PDF. The document identifies Elecrow's support team and is dated February 2019. [18] Download: https://www.elecrow.com/download/quote/PCB_Specification_FAQ.pdf [18]

Format and terms: PDF; no DRU, JSON, XML, CAD stackup file, spreadsheet, or HTML table is identified. [18] The document states no license or reuse terms; it should not be treated as open-licensed. [18]

Covered parameters include copper-weight-dependent trace width/spacing, holes, annular ring, silkscreen, castellated holes, stackup, and price-related service distinctions. [18] Minimum trace width/spacing is at least 0.15 mm for 1 oz copper and 0.25 mm for 2 oz; minimum via diameter is 0.25 mm and through-hole diameter is 0.3 mm. [18] Annular ring is at least 0.15 mm for 2-layer and 0.2 mm for 4-layer boards. [18] Silkscreen height must be at least 0.8 mm, width at least 0.15 mm, and letter spacing at least 0.15 mm. [18] Castellated holes must be at least 0.6 mm in diameter. [18] The comparison lists regular-board trace/space as 0.15 mm/6 mil, minimum drill as 0.3 mm, and specified stackup as unsupported; premium service lists 3 mil, 0.2 mm, and support, respectively. [18]

Mask sliver, edge plating, impedance, and prices are not specified in the cited specification. [18]

**Advanced Circuits capabilities brochure** - Company capability source; PDF. The evidence identifies it as "Advanced Circuits' Capabilities." [34]
Download: https://www.advancedpcb.com/getattachment/7dd0296e-2610-426e-b9c7-86e0456eaa25/Capabilities-Brochure-APRIL2014-WEBFINAL.pdf?lang=en-US
The title indicates April 2014; no explicit revision date or license/terms are stated in the cited content. [34]

Covered parameters include copper-weight-dependent internal track/space [34], external copper finished thickness and conductor width/spacing [34], drilling and plated-hole tolerances [34], pad diameter relative to drilled hole size [34], solder-mask clearance and web [34], and legend minimum stroke/width [34]. Representative rules: internal 1/2 oz copper is 0.00275" line / 0.003" space [34]; standard plated-hole size tolerance is +/- 0.003" [34]; preferred solder-mask web between surface-mount pads is 0.004", with 0.003" minimum for green [34]. Stack-up/material information is included [34], but the cited content does not specify impedance stack-up rules. [34] No cited content specifies castellations, edge plating, or price.

### Seeed Fusion PCB Specification

- **Source:** Seeed's support-knowledge-base article, "Fusion PCB Specification." [32]
- **Format and downloads:** The supplied source presents specifications in table-like entries; it does not identify a DRU, JSON, XML, CAD stackup, spreadsheet, or PDF download. [32] No download link is stated in the public material reviewed. [32]
- **License and date:** No license or terms are stated in the public material reviewed; it does not establish an open license. [32] The page gives a modified date of 2026/11/19 and content-updated dates of 2026-11-20 and 2026-12-04. [32]
- **Parameters covered:** Copper-weight-dependent minimum trace/spacing, drill sizes, annular rings, solder-mask dam width, silkscreen, and castellated holes are listed. [32] The public material reviewed does not specify edge plating, impedance stackup, or price. [32]
- **Representative rules:** For 1 oz copper, minimum trace/spacing options include 4/4, 5/5, and 6/6 mil; for 2 oz, 10/10 mil; for 3 oz, 15/15 mil. [32] NPTH drill diameter is 0.2-6.3 mm, with larger sizes milled; via annular rings are at least 0.1 mm and PTH rings at least 0.152 mm. [32] Solder-mask dams are at least 3.5 mil for green, 5 mil for white/black, and 4 mil for other colors. [32] Castellated holes are at least 0.50 mm. [32]

Source Type: Official manufacturer documentation provided by NextPCB [33].

Format: Structured HTML table [33].

License/Terms: No explicit license is stated [33].

Date: Undated [33].

Download / Tool Links: Impedance calculation parameter tool at https://www.nextpcb.com/pcb-impedance-calculator [33]; instant quote and design file upload at https://www.nextpcb.com/pcb-quote [33].

Parameters Covered:
The document covers layer count [33], impedance control and stackup structure [33], board dimensions and tolerances [33], board thickness and tolerances [33], outer and inner copper weights [33], FR-4 material Tg and dielectric constant [33], HDI structure ranks [33], gold finger beveling [33], and V-cut routing parameters [33]. Section headers exist for drill/hole size, annular ring, clearance, trace width and spacing, solder mask, and legend [33], but numeric parameters for copper-weight dependent track/space, drill, annular ring, mask sliver, silk, castellations, edge plating, and price are not provided in the text [33].

Representative Numeric Rules:
- Layer count: 1 - 32 layers [33].
- Impedance tolerance: +/-10% across 4 to 20 layer stackups [33].
- Maximum board dimensions: 1-2 layers up to 1500*600mm, 4 layers up to 1500*500mm, and 6+ layers up to 500*400mm [33]; minimum dimension is >=10x10mm [33].
- Dimension tolerances: CNC outline tolerance is +/-0.15mm and V-CUT tolerance is +/-0.2mm [33].
- Board thickness: 0.6mm to 3.2mm [33], with thickness tolerance of +/-10% for thickness >= 1.0mm [33] and +/-0.1mm for thickness < 1.0mm [33].
- Copper weights: Finished outer copper is 1 oz or 2 oz [33]; inner copper is 0.5 oz, 1 oz, or 2 oz [33].
- V-CUT rules: Angle of 30, 45, or 60 degrees [33], <=30 cuts [33], and residue thickness between 0.25mm and 0.4mm [33].

Official source: Sanmina corporate webpage, not a community source. It describes Sanmina as a manufacturer of advanced printed circuit boards.[38] The source is an undated HTML webpage; no publication or revision date is provided.[38] No explicit license or open-use terms are stated. No DRU, JSON, XML, CAD stackup, spreadsheet, HTML-table download, or PDF download is provided; the available links are informational pages and a contact page.[38][38]

Parameters actually covered:

- Copper-weight-dependent track/space: not stated.
- Drill: blind and backdrilled thru holes are covered for high-speed PCBs.[38]
- Annular ring: not stated.
- Mask sliver: not stated.
- Silkscreen: not stated.
- Castellations: not stated.
- Edge plating: not stated.
- Impedance stackup: signal-integrity analysis is covered, but no impedance stackup values are provided.[38]
- Price: not stated.

Representative numeric rules and conditions: high-speed PCBs support over 70 layers.[38] High-speed backplanes support panel sizes to 54 inches and over 70 layers.[38] Backplanes also cover dual-diameter holes, heavy copper layers, and connector expertise.[38] These capabilities are presented for high-speed and high-reliability PCB fabrication.[38]

### Community and vendor CAD artefacts

| Artefact | What is established | What is not established |
|---|---|---|
| PCBWay repository: https://github.com/pcbway/PCBWay-Design-Rules | CAD-tool folders including KiCad; repository created **23 August 2023**. [15] | Specific file schema, numeric coverage and licence were not validated from the root listing; README disclaims guarantees. [15] |
| Community KiCad DRU candidates: https://github.com/kms254/KiCad-CustomDesignRules and https://github.com/Cimos/kicad-druid | Public candidates were located for JLCPCB/PCBWay-oriented custom rules. | Exact contents, maintained revision and redistribution licences were not established. Treat as leads, not approved bundled data. |
| SparkFun defaults: https://github.com/sparkfun/SparkFun_Default_KiCad_Setup | Created **9 August 2023**; example projects with importable layer-stack, DRC, track and via defaults. [20] | Not established as a fabricator capability specification or comprehensive `.kicad_dru` library. It points to `LICENSE.md`; that licence was not validated here. [20] |

The material distinction is between **a file that KiCad can import** and **a licensed, current manufacturing contract**. Your loader should preserve that distinction and permit independently authored local profiles with citations.

**Decision:** Ship a transparent profile schema and a few reviewed profiles before attempting broad vendor coverage.

## 7. Manufacture From A Checked Release Package, Not One Preferred File

### Case study: rich exchange can preserve intent that geometry alone cannot

The published ODB++ specification is **Release 8.1 Update 4, August 2024**. It describes netlist points with access-related information, optional stackup data, backdrill attributes, IPC-4761 protection attributes and variant information. [46]

That is valuable only if your exporter populates those fields and the receiving process uses them. Format capability, exporter capability and supplier acceptance are three separate facts. A feature name in a specification does not prove that KiCad emitted it or that a fabricator interpreted it.

| Format | What the reviewed evidence establishes | What must remain explicit or separately checked |
|---|---|---|
| **IPC-2581C**, November 2020 | XML manufacturing/assembly transfer; Content, LogisticHeader, HistoryRec, BOM, ECAD and AVL structure. Public TOC includes stackup, impedance and backdrill sections. [17] | Detailed field semantics, via-protection mapping and variant completeness were not validated from the public TOC. Do not infer them merely from element names. |
| **ODB++ 8 family**, reviewed 8.1 Update 4 | Netlist/access records; optional `_stackup.xml`; backdrill depth/stub attributes; side-specific IPC via types; component/current-variant information. [46] | Verify each populated field and importer behavior; do not assume coupon generation or electrical coverage. |
| **Gerber X2** | KiCad documents test-point fabrication metadata affecting X2 output. [27] | Include independently checked drill and netlist data; do not equate a correct rendering with electrical-test completeness. |
| **Gerber X3**, Rev 2020.03 | Separate component layers; location, orientation, identification, outlines/pins and properties including MPN, mount type and height. [11] | Scope is technical information for one physical PCB, not commercial ordering. Variant-management semantics were not established. [11] |
| **IPC-D-356A** | KiCad's documented `ipcd356` command generates an IPC-D-356 netlist. [22] | The CLI description does not establish every revision-A field. Treat this as a netlist-test companion, not a substitute for a stackup, assembly package or fabrication drawing. |
| **IPC-2511 / GenCAM** | A public vendor description was located. | No validated modern open reader/writer, complete field mapping or KiCad CLI exporter was established. Do not prioritize implementation on this evidence. |
| **Gerber Job / `.gbrjob`** | Machine-readable fabrication documentation such as finish, thickness and materials; compatible with X1/X2 and permits partial implementation. Specification finalized in **April 2018**. [4] | Do not assume every required field is present merely because a job file exists. |
| **KiCad `.kicad_jobset`** | A local job-execution description run by `jobset run`. [22][45] | Not the Gerber Job specification and not a self-contained fabrication-data standard. |

The safest interchange strategy is redundancy with consistency checks: machine-readable geometry and intent, an independent netlist, and a human-readable fabrication/assembly description generated from the same frozen inputs.

### What KiCad 10 and development documentation actually list

| Output | KiCad 10 CLI | Reviewed master documentation, relevant to 11 development |
|---|---|---|
| Gerber | `pcb export gerbers` [22] | `pcb export gerbers` [45] |
| Drill | Drill export documented; map/report/tenting-related options appear in the reference. [22] | Map, report and separate tented-hit options documented. [45] |
| IPC-D-356 | `pcb export ipcd356` [22] | Same command. [45] |
| IPC-2581 | `pcb export ipc2581`; **B or C**, default **C**; variant selection documented. [22] | Same documented version choices and variant selection. [45] |
| ODB++ | `pcb export odb`; exact format-version option not specified in cited usage. [22] | Same command; compression options documented; exact version option not established. [45] |
| Positions | `pcb export pos` [22] | Side, format, units and variant options documented. [45] |
| BOM and automation | Predefined jobset execution is documented. [22] | `sch export bom` and jobset execution are documented. [45] |

**Do not describe master documentation as a confirmed stable KiCad 11 release.** Also, the examined excerpts do not establish a dedicated X3 CLI switch or complete backdrill/protection serialization. KiCad's editor documents via backdrilling and protection settings, but the reviewed passages do not prove their preservation in every export path. [27]

### Open software: approved evidence versus candidates

KiKit is the verified **MIT** option for panelization and export orchestration in this assessment. [2] The CLI documents establish local KiCad export functionality, not a complete standalone-library licensing analysis.

Public candidate projects were located at https://github.com/nam20485/OdbDesign, https://gitlab.com/gerbolyze/gerbonara and https://github.com/Argmaster/pygerber. Their exact licences, supported revisions and read/write completeness were **not validated here**. They should not be declared approved dependencies or full IPC-2581/ODB++/X3 solutions on the strength of repository descriptions. No independently verified open GenCAM implementation or complete IPC-2581C library was established.

### Recommended handoff contents

Generate a canonical release manifest identifying board/project revision, selected process profile, stackup, output names, units/origin, variant and unresolved exceptions. Include copper/mask/paste/legend and outline data; plated/non-plated and special drill information; independent netlist; fabrication notes; impedance and coupon requirements; via protection/backdrill intent; and variant-specific BOM, placement and assembly drawings.

Check each representation against the frozen board and against its companions. Preserve distinctions such as finished hole versus production tool, tented versus filled/capped, board versus panel, and default versus selected assembly variant.

This extends your existing Gerber/drill-versus-netlist audit; it does not replace it. Byte-for-byte determinism should apply to the engine's canonical package. Third-party archive timestamps or ordering need separate normalization or comparison rules; do not assume an exporter is reproducible without testing it.

**Decision:** Add a loss-aware release manifest and fail explicitly when an output cannot carry required manufacturing intent.

## 8. Optimize Published Cost Discontinuities, Not Claimed Savings

### Case study: smallest drill can matter more than one fewer via

PCBWay's capability table lists a **0.15-6.0 mm** CNC drill range, while noting extra charges for holes below **0.2 mm** or above **6 mm**. [19] A route that removes a few ordinary vias but introduces one smaller drill can therefore move into a different commercial condition. The table establishes the surcharge condition, not the amount saved by avoiding it.

JLCPCB's extra-charge page is dated **10 November 2026** and says final pricing is generally based on its calculator, with additional charges possible during file review. It identifies conditions including more than **150,000 drill holes per square metre** and board area above **650 square centimetres**, with additional area increments. [25] These are usable threshold indicators, not a complete offline quote function.

| Layout decision | Deterministic optimization opportunity | Limit |
|---|---|---|
| Via count and hole density | Count holes and density; avoid a known threshold where possible | No universal per-via price was established. |
| Smallest drill | Prefer a larger permitted drill if escape and electrical constraints remain satisfied | Service-specific and potentially chargeable. [19] |
| Track/space class and copper weight | Minimize required process class, not simply trace length | Starting copper affects achievable isolation and classification. [37] |
| Layer count | Compare declared stackup alternatives outside the core routing run | Do not change reference/impedance assumptions automatically. |
| Board area and panel utilization | Optimize outline/panel alternatives under mechanical constraints | Pricing is nonlinear and service-specific. [25] |
| Blind/buried/microvias | Penalize declared process constructions and lamination classes | No complete public offline process-price function was established. |
| Gold fingers and exposed finish area | Preserve explicit finish/bevel requirements and measure relevant geometry | A full universal gold-finger cost model was not established. |
| Impedance control and coupons | Track required processes and panel allocation | Do not remove required control to improve a surrogate price. |

Eurocircuits explicitly links classification to pooling eligibility and price, so a **tier-aware objective** has stronger evidence than a smooth invented dollar function. [37] Use lexicographic priorities: electrical legality, completed required connectivity, process feasibility, then declared manufacturing tier and secondary geometry.

No controlled, public benchmark found in this assessment establishes dollar savings for this engine from DFM-aware routing. Report threshold crossings, estimated cost under a named frozen schedule and resulting routing trade-offs. Do not publish a savings percentage without an applicable price schedule and comparable baseline.

**Decision:** First optimize provable process-class avoidance; leave exact quotations and procurement decisions outside the local router.

## 9. Synthesis: Match Each Model To Its Evidence And Owner

The most important tension is that **electrical routability, assembly symmetry, fixture access and fabrication yield are different optimization problems**. A new test pad consumes routing space; a larger via can improve process margin but block BGA escape; balancing copper can disturb a reference structure; a thermal connection can help operation but alter soldering behavior. The correct response is explicit ownership and priority, not a single blended score with undocumented weights.

| Strategy | Mechanism and scope | Evidence and time horizon | Main trade-off and recommended owner |
|---|---|---|---|
| Supplier capability profiles | Bound geometry for a selected process | Direct supplier tables; changes with service revisions. [30][19][37] | Conservative rules reduce routing freedom; profile maintainer owns applicability. |
| Test-access planning | Select physically reachable electrical targets | Fixture-specific recommendations; must be agreed before fixture design. [13][31] | Access versus area, loading and probe mechanics; test engineer supplies test intent. |
| Pad-neck and via-wicking control | Modify local copper and escape geometry | Direct assembler/component guidance; useful during routing. [21][16][41] | Assembly process window versus current/thermal needs; router proposes, assembly profile constrains. |
| Copper-balance analysis | Detect density asymmetry | Qualitative manufacturing evidence, not a calibrated bow predictor. [26] | Yield concern versus electrical planes; report first, fabricator approves fill policy. |
| Panel-aware placement | Reserve handling, separation and registration geometry | Explicit supplier panel rules and open tooling. [2][3] | Utilization versus handling/overhang; panel process owns dimensions. |
| Rich manufacturing exchange | Carry intent as well as shapes | Format fields are documented, exporter/receiver behavior must be checked. [46] | Interoperability versus implementation burden; release pipeline owns consistency. |
| Tier-aware cost | Avoid known capability/surcharge transitions | Published conditions, incomplete price functions. [19][37][25] | Cost versus electrical/routing margin; user selects the schedule and priorities. |

Two divergences are especially useful. First, OSH Park's service stackup overrides CAD settings, whereas Wuerth offers downloadable stackup artefacts: both require process identity, but the appropriate import workflow differs. [28][14] Second, Multi-CB's manufacturing-oriented grid-fill advice contains an electrical-frequency qualification, while Infineon's thermal-pad guidance is package-specific: neither should become an unconditional copper-generation rule. [26][42]

For your current baseline, do not switch every DFM objective on simultaneously. Begin in report-only mode, then activate narrowly scoped behaviors. Preserve the existing completed-board baseline, compare unresolved connections, and reject any change that introduces electrical, geometry or KiCad DRC regressions. Those are proposed acceptance gates aligned with your stated requirements, not new benchmark results.

**Decision:** The best initial product is an explainable, deterministic manufacturing-aware router, not an autonomous factory-process simulator.

## 10. Ranked Implementation And Experiment Table

**All benefits below are expected mechanisms, not measured outcomes.** Small/medium/large are engineering effort estimates. Every proposal uses local files, deterministic algorithms and open implementations; none requires cloud services, LLM calls or a proprietary runtime. Operation-count ceilings, stable ordering and cross-platform byte comparisons apply to every experiment.

| Rank and capability | Mechanism and required data | Expected benefit and target boards | Cost, risks and overlap | Cheapest experiment and explicit rejection condition |
|---|---|---|---|---|
| **1. Versioned process-profile compiler - new** [30][37] | Compile service, copper, layer, drill, mask and process conditions into a local typed rule model with provenance. | Avoid incompatible geometry and conflicting defaults; all boards. | **Medium.** Risk: stale/incorrect applicability. Extends planned custom-rule support, but adds manufacturing identity and conditions. | Encode one ordinary two-layer and one heavier-copper profile; test exact boundary cases. Reject if any condition cannot be traced to its source or results vary by platform. |
| **2. Test-access analysis and bounded insertion - new** [13][31] | Enumerate exposed candidates; conflict-graph selection; route selected pads. Data: net/test intent, pad/mask geometry, fixture profile and no-probe restrictions. | Make uncovered nets actionable; ordinary two-layer and BGA boards, with explicit HV restrictions. | **Large.** Risk: congestion, stubs and unsafe exposure. Uses existing escape/repair machinery; objective itself is new. | Start report-only on one sparse and one dense board, then insert only a previously uncovered net's target. Reject automatic mode if it adds DRC errors, loses completed connectivity or cannot meet its declared access geometry. |
| **3. Passive pad-neck symmetry - new** [21] | Pair passive pads and constrain near-pad entry width/neck before widening or joining planes. Data: footprint roles and assembly profile. | Reduce flagged asymmetry on small-passive digital and power-control regions. | **Medium.** Risk: conflicts with current capacity or thermal requirements. Not the same as the planned operational thermal solver. | Synthetic two-pad cases plus existing boards; compare the stated symmetry measure. Reject if improvement requires violating electrical rules or if route completion regresses. |
| **4. Wicking-aware escape and via protection intent - substantial extension** [16][23][41] | Distinguish via-near-pad, via-in-pad, tented, filled and capped constructions; block unsupported combinations. Data: package, mask and side-specific protection. | More credible BGA and exposed-pad escape choices. | **Medium.** Risk: inferring process intent from legacy files. Extends planned advanced vias and fabrication checks. | Create tented-only, filled/capped and unresolved-intent cases. Reject if any required distinction is silently lost on board or manufacturing export. |
| **5. Panel-aware placement and routing boundaries - new** [3][36] | Model rails, tabs, scoring, routing, overhang and fiducials separately from finished outline. Data: panel profile and body envelopes. | Prevent late panel/connector conflicts; small boards and overhanging connectors. | **Medium.** Risk: overly restrictive generic keep-outs. Overlaps existing tool-access checks only at the final collision stage. | One panel with an overhanging connector and alternative separation methods. Reject if the model cannot distinguish their keep-outs or changes individual-board electrical connectivity. |
| **6. Fixture-access and support planner - new test domain** [31][24] | Model height-dependent probe access and support exclusions; report concentrated probe loads without claiming calibrated deflection. Data: heights, probe/support profiles and board geometry. | More fixture-ready layouts; larger and mechanically vulnerable assemblies. | **Medium.** Risk: false confidence without force/material data. Extends general tool-access work to test fixtures. | Reproduce a supplied fixture/profile's collision cases. Reject force/flex prediction until validated data exist; reject geometry implementation on any missed declared collision. |
| **7. Loss-aware manufacturing release package - substantial extension** [4][46] | Canonical manifest plus consistent board/panel/variant, protection, drill and stackup intent across outputs. | Reduce CAM ambiguity; all boards, especially advanced-via and HV releases. | **Medium.** Risk: format support mistaken for emitted content. Extends existing export/netlist audits rather than replacing them. | Synthetic package containing one instance of every supported special feature. Reject if unsupported intent disappears without a hard error or declared sidecar requirement. |
| **8. Copper-density and layer-symmetry report - new** [26] | Fixed-grid density calculation and opposing-layer comparisons. Data: final filled copper and stackup; supplier thresholds optional. | Flag manufacturing review areas; multilayer and large power boards. | **Small** for reporting, larger for automatic fill. Risk: implying a warpage prediction or damaging electrical planes. Native pours already planned. | Deterministic balanced/asymmetric synthetic boards. Reject an automatic-fix stage if it changes connectivity/reference intent; reject quantitative warpage claims without calibration. |
| **9. Threshold-aware manufacturing cost objective - new** [19][37][25] | Track smallest drill, geometry class, area, hole density and declared special processes against frozen schedules. | Avoid demonstrable tier crossings; dense two-layer and BGA boards. | **Medium.** Risk: optimizing an obsolete or incomplete schedule. Via reduction alone is already planned. | Compare alternatives around one documented threshold. Reject dollar outputs lacking all necessary schedule inputs, or any result that trades electrical legality for cost. |
| **10. Backdrill and coupon intent workflow - new workflow around planned impedance work** [46] | Store entry/stop/stub intent and panel coupon requirements, with explicit unresolved supplier parameters. | More complete high-speed multilayer handoff; selected large boards. | **Medium.** Risk: nominal geometry confused with achieved stub tolerance. Overlaps impedance and advanced-via plans. | One declared backdrill case exported through each chosen format. Reject if entry/stop/stub intent cannot be recovered or is silently approximated. |
| **11. Assembly-process placement profile - new process model, later priority** [39][42] | Package-specific courtyard/rework envelopes and declared wave/selective/reflow process exclusions. Data: trusted footprint/body/height/process records. | Fewer late assembly-placement conflicts; mixed-technology boards. | **Large.** Risk: poorly sourced universal courtyard/shadow rules. Existing tool-access and thermal placement work are partial overlaps. | One assembler-approved package/process subset. Reject generalization to other packages or processes until their constraints are supplied; reject any change that violates the original footprint's land-pattern intent. |

Ranks 1-3 are the strongest first tranche. Ranks 4, 7 and 10 contain important extensions to already planned features and should not be marketed as wholly independent new subsystems.

### Ideas to reject or defer

- **Reject a universal right-angle/acid-trap ban.** The reviewed modern-process discussion is qualified and supplies no yield benchmark. Retain real minimum-feature checks. [40]
- **Reject tenting as a universal via-in-pad solution.** Tented, plugged, filled and capped constructions are materially different. [23]
- **Reject automatic copper thieving solely to equalize a scalar density score.** Electrical-plane requirements and supplier processes constrain it. [26]
- **Reject a universal test-pad or courtyard table.** Fixture and package examples demonstrably differ. [31][24][39]
- **Defer autonomous stencil/paste redesign, calibrated board-flex prediction and press/plating simulation.** The required process models were not established.
- **Do not count teardrops, annular-ring/sliver checks, thermal reliefs, BOM variants, placement coordinates or ordinary tool-access checks as new.** They already appear in your context.

## 11. Explicit Evidence Gaps

The following were searched for but **not established in the reviewed public evidence**. This is not a claim of worldwide nonexistence.

1. A licensed, versioned, cross-vendor JSON/XML capability dataset covering all requested fabrication and assembly fields and price breaks.
2. Fully inspected and licence-cleared AISLER KiCad rule files, PCBWay repository rules, SparkFun settings and community `.kicad_dru` sets suitable for redistribution with the engine.
3. Complete numeric machine-specific DFT profiles for Keysight, Teradyne, SPEA, Takaya and Seica, including force, approach geometry and validated board-flex limits. Public product material was located, but not a complete comparable profile.
4. A public SMTA/iNEMI rule set validated here as a directly implementable, unrestricted numeric test-access specification.
5. Complete applicable tables from IPC-2221, IPC-7351, IPC-7093, IPC-7095 and IPC-A-610; or a complete class-by-class annular-ring/breakout acceptance matrix. No missing standard values have been reconstructed.
6. A validated public PCB automatic-testpoint-placement algorithm with reproducible benchmarks matching your board set. Search results included unrelated IC/BIST insertion work; that is not evidence for PCB probe placement.
7. Universal BGA dog-bone dimensions, track-entry angles, courtyard values, wave-shadowing distances or component-overhang limits.
8. A calibrated public model translating copper imbalance into bow/twist, resin starvation or plating yield for the proposed engine.
9. A verified public IPC-2581C schema/licensing package and complete field mapping for every requested feature; a validated open GenCAM implementation; and licence/revision/read-write audits of the candidate interchange libraries.
10. Confirmation that every KiCad 10 export preserves protection/backdrill intent, a dedicated verified X3 CLI path, or a stable KiCad 11 release corresponding to the master documentation.
11. A complete public offline price function covering drill count and diameter, fine geometry, layer count, area, HDI construction, gold fingers and impedance control simultaneously.
12. Controlled evidence of manufacturing-cost or yield savings from these proposed changes on your engine's boards.

The recommendations deliberately stop short of those claims. They remain useful as local, deterministic engineering changes with clear rejection gates.

## References

1. *Bow and Twist on a PCB - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/understanding-manufacturing-tolerances-on-a-pcb/bow-and-twist-on-a-pcb/
2. *GitHub - yaqwsx/KiKit: Automation tools for KiCAD · GitHub*. https://github.com/yaqwsx/KiKit
3. *Customer Panel Basics - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/panel-guidelines/customer-panel-basics/
4. *Gerber Job - Official Gerber Format Website*. https://www.ucamco.com/en/gerber/gerber-job-file
5. *BASIC Design Rules - englisch*. https://www.we-online.com/files/pdf1/basic-design-rules-0423-cbt-en.pdf
6. *Breaking Down PCB Pricing: How is the Cost Determined*. https://jlcpcb.com/blog/pcb-pricing-breakdown
7. *GitHub - AislerHQ/aisler-support: AISLER support files · GitHub*. https://github.com/AislerHQ/aisler-support
8. *Via in Pad - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-assembly-guidelines/via-in-pad/
9. *Examples - KiKit — Automation for KiCAD*. https://yaqwsx.github.io/KiKit/latest/panelization/examples
10. *Design Parameters - Multi Circuit Boards*. http://www.multi-circuit-boards.eu/en/pcb-design-aid/design-parameters.html
11. *Microsoft Word - Gerber X3 Specification 2020.03.docx*. https://www.ucamco.com/files/downloads/file_en/376/the-gerber-x3-specification-2020-03_en.pdf
12. *Copper Layers - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-design-guidelines/copper-layers/
13. *https://genesysind.com/user/pages/06.dft-guidelines/Genesys-DFT-Guidelines-v2_0.pdf*. https://genesysind.com/user/pages/06.dft-guidelines/Genesys-DFT-Guidelines-v2_0.pdf
14. *Altium Designer stackups for printed circuit boards | Würth Elektronik: Optimize your designs*. https://www.we-online.com/en/products/printed-circuit-boards/basic/stackups-altium-designer
15. *GitHub - pcbway/PCBWay-Design-Rules · GitHub*. https://github.com/pcbway/PCBWay-Design-Rules
16. *Solder Escape/Wick - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-assembly-guidelines/solder-escape-wick/
17. *IPC-2581C table of contents*. https://www.electronics.org/TOC/IPC-2581C-toc.pdf
18. *B*. https://www.elecrow.com/download/quote/PCB_Specification_FAQ.pdf
19. *PCB Capabilities - Custom PCB Prototype the Easy Way - PCBWay*. https://www.pcbway.com/capabilities.html
20. *GitHub - sparkfun/SparkFun_Default_KiCad_Setup: A handful of example KiCad projects containing the defaults most used by SparkFun. · GitHub*. https://github.com/sparkfun/SparkFun_Default_KiCad_Setup
21. *Tombstoning - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-assembly-guidelines/tombstoning
22. *Table of Contents*. https://docs.kicad.org/10.0/en/cli/cli.html
23. *No Job Name*. https://www.eurocircuits.com/content/uploads/2024/05/IPC-4761.pdf
24. *Chapter 3: Printed-Wiring Boards (PWBs)*. https://www.testcoach.com/wp-content/uploads/2016/04/In-Circuit_DFT.pdf
25. *In what cases will there be charged extra?*. https://jlcpcb.com/help/article/In-what-cases-will-there-be-charged-extra
26. *Copper balance - Multi Circuit Boards*. https://www.multi-circuit-boards.eu/en/pcb-design-aid/copper-balance.html
27. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
28. *OSH Park Docs ~ KiCad ~ Design Rule Setup*. http://docs.oshpark.com/design-tools/kicad/kicad-design-rules
29. *2 Layer 1.6mm 35 µm ENIG Design Rules - 🔎 Design Rules - AISLER Creative Community*. https://community.aisler.net/t/2-layer-1-6mm-35-m-enig-design-rules/3732
30. *PCB Manufacturing & Assembly Capabilities - JLCPCB*. https://jlcpcb.com/capabilities/pcb-capabilities?from=blog
31. *DESIGN GUIDELINES FOR IN-CIRCUIT TESTABILITY*. https://offers.jjsmanufacturing.com/hubfs/ebook_pdfs/Design_guidelines_for_in-circuit_testability.pdf?hsLang=en-gb
32. *Fusion PCB Specification*. https://support.seeed.cc/portal/en/kb/articles/fusion-pcb-specification?from=blog
33. *PCB Capabilities - NextPCB*. https://www.nextpcb.com/pcb-capabilities
34. *Capabilities Brochure April2014 Webfinal*. https://www.advancedpcb.com/getattachment/7dd0296e-2610-426e-b9c7-86e0456eaa25/Capabilities-Brochure-APRIL2014-WEBFINAL.pdf?lang=en-US
35. *Methods of printed circuit board pricing optimisation - TS PCB EN*. https://tspcb.pl/en/knowledge-centre/compendium/pcb-documentation/methods-of-printed-circuit-board-pricing-optimisation
36. *Fiducials - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-assembly-guidelines/fiducials
37. *Classification - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-design-guidelines/classification
38. *Manufacturing Advanced Printed Circuit Boards | High Speed & High Reliability PCB Fabrication | Sanmina*. http://sanmina.com/contract-manufacturing-design/printed-circuit-boards
39. *PCB Design Perfection Starts in the Cad Library Part 1 – The 1608 (Eia 0603) Chip Component*. https://www.electronics.org/system/files/technical_resource/E6&S17_01.pdf
40. *Acid Traps*. https://www.nextpcb.com/blog/acid-traps
41. *Recommendations for Board Assembly of Infineon Ball Grid Array Packages*. https://www.infineon.com/assets/row/public/packages/73/package_download/infineon-board-assembly-recommendations-bga-package-en.pdf
42. *Document title*. https://www.infineon.com/assets/row/public/packages/73/package_download/infineon-board-assembly-recommendations-general-package-en.pdf
43. *PCB Outline: The most frequent mistakes in PCB data - Eurocircuits*. https://www.eurocircuits.com/newsletter/pcb-outline-frequent-mistake-pcb-data
44. *Home | IPC- 2581 Consortium*. https://www.ipc2581.com/
45. *Table of Contents*. https://docs.kicad.org/master/en/cli/cli.html
46. *ODB++Design Format Specification*. https://odbplusplus.com/wp-content/uploads/sites/2/2024/08/odb_spec_user.pdf
47. *No-Legs Footprint for TC2030 Plug-of-Nails™ - No-Legs Version*. https://www.tag-connect.com/wp-content/uploads/bsk-pdf-manager/2026/10/No-Legs-TC2030-Footprints.pdf
