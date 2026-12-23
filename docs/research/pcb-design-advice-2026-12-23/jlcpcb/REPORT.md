# Manufacturing Limits for KiCad Automation on Rigid FR-4

## Executive Summary

- **Use a fabrication profile, not the article as a rule file**: JLCPCB’s capability page gives **0.10/0.10 mm** trace/space for 1–2-layer, 1 oz boards and **0.09/0.09 mm** for multilayer boards. These differ from the article’s generic figures. The capability page has **no displayed publication date**; the article was updated **16 December 2026**. [2][2][1]
- **Separate component holes from vias**: JLCPCB specifies **0.20 mm via-hole-to-track**, **0.28 mm minimum / 0.35 mm recommended PTH-to-track**, and **0.20 mm NPTH-to-track**. One universal “hole clearance” is insufficient. [2][2][2]
- **Preserve explicit manufacturing margins**: the capability page’s 1 oz PTH rings are **0.18 → 0.25 mm** for two layers and **0.15 → 0.20 mm** for multilayer: recommendation margins of **0.07 and 0.05 mm radially**, respectively. These are PTH figures, not permission to apply the same dimensions to every via. [2][2][2]
- **Account for finished dimensions**: JLCPCB publishes **±20% track-width tolerance**. If a calculation requires a finished minimum width, dividing by **0.8** gives a nominal-width allowance of **25%**, subject also to copper-thickness tolerance. This is a derived engineering allowance, not an additional JLCPCB design rule. [2]
- **Do not adopt the article’s current table unchanged**: its 20 entries are only approximate, at about **10°C rise**. Against the stated IPC-2221 equation, **19 of 20 are narrower** when calculated with nominal 35/70 µm copper; only the 0.5 A external 1 oz entry is wider. IPC-2152 still requires thermal-context assessment rather than a universal replacement table. [1][1][17][19]
- **Mask rules changed explicitly in 2025**: the capability page states that its **June 2025 LDI upgrade** permits **1:1 pad/opening size**; repeat orders follow the previous production file. That does not establish zero registration error. [2][2]
- **IPC acceptance is not a nominal CAD dimension**: design ring, finished ring, drilling diameter, finished hole and registration allowance must remain separate. Publicly accessible numeric summaries do not establish a complete E/F and B/C revision comparison. [3][4][5][6]
- **Copper balance is a risk metric, not a universal pass/fail percentage**: measured work supports symmetrical copper distribution, but does not justify treating a blanket “10% balance” rule as an IPC requirement. [31][32][33]

**Evidence classes used below:** **A** = directly supported by a manufacturer capability, official KiCad material, official IPC text available in the evidence, or an identified measurement paper; **B** = article, secondary interpretation, or isolated author/company guidance not independently established as a standard; **C** = requested material not verified. Manufacturer capability establishes a supplier’s published process claim, not an independent yield guarantee. Derived recommendations are labeled explicitly.

## JLCPCB Geometry and Published Changes

**Implement the capability page as a conditional profile, with separate hard limits and preferred routing targets.** All dimensions below are millimetres. Source for this table: JLCPCB rigid-PCB capabilities, **no displayed page date**, evaluated as the retained current page. These are **A: manufacturer-published** limits, not universal rigid-FR-4 limits. [2][2]

| Feature and conditions | Published minimum | Published recommendation / qualification |
|---|---:|---|
| Trace/space, 1 oz, 1–2 layers | 0.10 / 0.10 | No universal extra margin given |
| Trace/space, 1 oz, multilayer | 0.09 / 0.09 | 3 mil locally accepted for BGA fan-out; not a global rule |
| Trace/space, 2 oz, two layers | 0.16 / 0.16 | — |
| Trace/space, 2 oz, multilayer | 0.15 / 0.15 | — |
| Trace/space, two layers, 2.5 / 3.5 / 4.5 oz | 0.20 / 0.25 / 0.30, respectively, for both width and space | Do not relabel as 2 / 3 / 4 oz |
| PTH annular ring, two layers, 1 oz | 0.18 | ≥0.25; +0.07 radial margin |
| PTH annular ring, multilayer, 1 oz | 0.15 | ≥0.20; +0.05 radial margin |
| PTH annular ring, 2 oz | 0.254 | Applies to listed two-layer and multilayer cases |
| Inner-layer via-hole-to-copper | 0.20 | Distinct from component PTH |
| Inner-layer PTH-pad-hole-to-copper | 0.30 | Distinct from via |
| Via-hole-to-track | 0.20 | Hole-edge distance, not via-pad spacing |
| PTH-to-track | 0.28 | 0.35 preferred; +0.07 |
| NPTH-to-track | 0.20 | — |
| Pad-to-track, 1 oz | 0.10 | Stay well above where possible; local BGA exception 0.09 |
| Different-net SMD pad-to-pad | 0.15 | Minimum pad size 0.25 × 0.25 |
| Routed edge/slot copper clearance | 0.20 | Routing dimensional tolerance ±0.20 regular / ±0.10 precision |
| V-cut edge copper clearance | 0.40 | Dimensional tolerance ±0.40; board thickness ≥0.60 |

The detailed entries matter more than the page’s abbreviated headline fields: its PTH-ring heading says ≥0.20 mm, but the explanatory rows explicitly distinguish **0.18/0.25** and **0.15/0.20**. Store the conditional rows rather than flattening the heading into a global minimum. Likewise, a BGA exception must require a local region or footprint selector. [2][2][2][2]

For drilling, the same capability page lists **0.30 mm minimum for one layer**, **0.15 mm for two-layer and multilayer boards**, with **0.10 mm** holes conditional on **≤1 mm board thickness and ENIG/OSP**, at extra cost. It calls the latter microvias; that terminology alone does not specify a laser-via stack construction. Through-hole size tolerance is **+0.13/−0.08 mm**, hole-position tolerance **±0.075 mm**, and **PTH ≥0.50 mm** is recommended to avoid mask/tin obstruction. Component lead fit must therefore be checked using finished-hole tolerance, not the via drill minimum. [2][2][2][2]

The retained capability evidence additionally gives **0.20 mm via-hole-to-hole** versus **0.45 mm pad-hole-to-hole**. Preserve those feature distinctions; they are not copper-pad clearances. [2]

**2025/26 change evidence:** the capability page directly identifies the June 2025 LDI change. By contrast, a blog updated in 2026 is not evidence that every number on it changed in 2026. The article under review, published **28 October 2025**, updated **16 December 2026**, remains **B** for its generic 5/5 mil, 3.5/3.5 mil, drill and ring advice where the process scope is missing or conflicts with detailed capabilities. A complete dated manufacturing-change log was **not verified (C)**. [2][1][1]

**Developer recommendation, not a manufacturer requirement:** retain manufacturer minimums as errors and preferred values as routing costs/warnings. If additional house margins are chosen, identify them as policy. Do not automatically add the full edge dimensional tolerance to a manufacturer’s stated edge-clearance rule: first establish whether that tolerance is already incorporated in its DFM requirement.

## Annular Ring and Registration

**Use a tolerance stack, and keep design requirements separate from finished-board acceptance.** The public evidence supports the design relationship

**land diameter = hole basis + 2 × required residual ring + fabrication allowance**.

The hole basis differs: finished hole for external-ring assessment versus drilled hole for internal-ring assessment. The fabrication allowance is diametral; a radial displacement budget enters twice. This distinction prevents both under-budgeting and double-counting. The numeric interpretation is supported by secondary explanations, including Altium’s annular-ring discussion, **updated 4 January 2022**; it is **B for the exact IPC attribution**, not a substitute for licensed revision-controlled standard text. [3][3]

| Item | Best-supported interpretation | Evidence status |
|---|---|---|
| IPC-6012 Class 2 acceptance | Limited breakout can be acceptable; do not interpret this as a recommended zero-ring CAD design | B: multiple summaries, not a verified full E/F comparison |
| IPC-6012 Class 3 acceptance | Commonly reported external residual ring 0.050 mm and internal 0.025 mm | B for exact revision scope and exceptions |
| IPC-2221 design allowance | Frequently reproduced A/B/C fabrication allowances 0.40 / 0.25 / 0.20 mm | B; distinguish producibility levels from product classes |
| JLCPCB PTH design rings | Use the larger process-specific values in the preceding section | A, manufacturer capability |
| IPC-6012E/F and IPC-2221B/C revision differences | Complete numeric comparison not established | C |

Official IPC previews establish the relevant sections and tables, but a table of contents does not prove their numeric contents. IPC-6012E preview, **February 2020**, and IPC-2221B preview, **November 2012**, are therefore useful for locating requirements, not authorizing invented E/F or B/C equivalence. A working draft’s additional allowances must not silently become final-revision requirements. **IPC-2222’s precise aspect-ratio and land-related tables were not verified sufficiently to implement them.** [5][6][4][36]

**Measured evidence argues against using acceptance minima as router targets.** The retained multi-supplier process-capability study reports median breakout probabilities of approximately **69.7%, 42.8%, 14.2%, 5.1% and 1.1%** at **4, 5, 6, 7 and 8 mil** rings, respectively. These are coupon/process observations, not expected failure rates for current JLCPCB orders. The data are not uniformly monotonic at larger ring sizes, and supplier/sample differences matter. Another microsection study found materially different residual rings with **20 versus 25 mil pads** and **25–50 µm** imposed offsets. [7][8]

The measurement evidence is **A for the reported experiment**, but its source URLs and full bibliographic conditions were not retained sufficiently for a reproducible supplier qualification in this report. Treat it as evidence that the tolerance budget matters, not as a numerical yield model. **Largest unresolved issue:** the complete licensed IPC revision text, including breakout restrictions at conductor junctions and exceptions. Release a Class 3 profile only after that review and fabricator agreement.

## Copper Weight and Trace Geometry

**Copper weight must be an input to the geometry profile; a single 4 mil rule is unsafe.** Starting foil, finished outer copper and inner foil are different quantities. The following is a partial verified inventory, not the requested complete six-vendor, five-weight, two-layer-type matrix. Missing cells must remain unavailable rather than be interpolated. [2][9][10]

| Manufacturer / primary publication | Supported values | Important missing conditions |
|---|---|---|
| JLCPCB, no displayed date | 1 oz: 0.10/0.10 mm on 1–2 layers, 0.09/0.09 multilayer; 2 oz: 0.16/0.16 two-layer, 0.15/0.15 multilayer; width ±20% | Complete separate inner/outer 0.5/1/2/3/4 oz matrix not established |
| PCBWay standard capabilities, no displayed date | Generic 0.10 mm minimum; inner copper choices include 1/1.5/2/3/4 oz | Generic minimum must not be applied to every weight; complete matched matrix/tolerance unavailable |
| OSH Park services, retained page dated 17 December 2026 | Standard two-layer 1 oz purple-mask ENIG service: 6/6 mil; 2 oz service also lists 6/6 mil | These are separate services; no 0.5–4 oz inner/outer family established |
| Eurocircuits classification, retained guidance dated 24 June 2014 | Outer width/space in mm at 0.5/1/2/3 oz: 0.10/0.125; 0.15/0.20; 0.20/0.25; 0.25/0.30. Inner corresponding width/space: 0.10/0.10; 0.15/0.15; 0.20/0.20; 0.25/0.25 | Historical table; not proven current for all order classes; 4 oz missing |
| Advanced Circuits, retained capability table, no displayed date | Inner/outer heavy-copper data were present | Column alignment was not reliable enough to publish numeric cells; C for requested matrix |
| Würth BASIC rules, April 2023 | Separate starting-foil, outer-plating and inner-layer rules; selected values below | 4 oz and a complete finished-width tolerance matrix not established |

For Würth, the retained tables give **outer minimum spacing, standard/advanced**, of **120/100, 180/160, 275/225 and 390/320 µm** at **0.5, 1, 2 and 3 oz starting foil**. Corresponding inner spacing is **100/75, 120/100, 180/150 and 250/225 µm**. At 1/2/3 oz the minimum possible widths are **120/125/150 µm outer** and **60/125/175 µm inner**. Width and spacing are not interchangeable; “advanced” is a process class requiring selection, not an invitation to lower every rule. The source’s starting-foil framing must accompany these values. [9][10]

The Eurocircuits and Würth dates above describe the retained guidance, not a guarantee that every service remains unchanged in December 2026. PCBWay’s copper compensation figures are also not finished-width tolerances. Do not turn process artwork compensation into an acceptance band. [15][13][16]

**Margin calculation:** for JLCPCB’s width tolerance, a nominal **0.25 mm** trace can be **0.20 mm** wide. Thus a thermal design needing 0.25 mm finished width would require **0.3125 mm nominal** if width variation alone is budgeted. This does not prove a spacing tolerance, nor account for trapezoidal cross-section or minimum finished copper. No complete, directly comparable six-vendor measured open/short defect-rate dataset or finished-width-tolerance matrix was verified (**C**). Do not rank these suppliers by yield from published minimum dimensions. [2]

## Trace Current and Temperature Rise

**The article’s approximate table is not an adequate current-rating engine.** Source: JLCPCB article, **updated 16 December 2026**. It labels the table as approximately **10°C rise**, but does not supply sufficient environmental and geometric conditions to guarantee that rise. [1][1]

For the requested IPC-2221 comparison, use the stated relation

**I = k × ΔT^0.44 × A^0.725**, with **k = 0.048 external / 0.024 internal**, A in mil².

The following is a **derived calculation**, using 35 µm for 1 oz and 70 µm for 2 oz; values are rounded mil. Each cell is **article / calculated width**. The relation is documented in the retained formula sources, but should not be described as a universal physics law or a verified new-revision IPC requirement. [17][18]

| Current | External 1 oz | Internal 1 oz | External 2 oz | Internal 2 oz |
|---:|---:|---:|---:|---:|
| 0.5 A | 5 / 4.5 | 10 / 11.7 | 2 / 2.2 | 5 / 5.8 |
| 1 A | 10 / 11.7 | 20 / 30.4 | 5 / 5.8 | 12 / 15.2 |
| 2 A | 30 / 30.4 | 50 / 79.1 | 12 / 15.2 | 30 / 39.6 |
| 3 A | 50 / 53.2 | 85 / 138.4 | 20 / 26.6 | 45 / 69.2 |
| 5 A | 100 / 107.7 | 175 / 280.4 | 40 / 53.9 | 90 / 140.2 |

With the explicitly stated **35/70 µm basis**, **19 of 20 entries are below the calculated requirement**; only **0.5 A external 1 oz** is above it. The table is the controlling comparison. Small differences depend on the oz-to-thickness convention and rounding; large inner-layer shortfalls do not. At 5 A, for example, the article’s 90 mil internal 2 oz width is about **36% below** the calculated 140 mil requirement. [1][1][17]

**IPC-2152 is not equivalent to halving an external current coefficient for internal layers.** Official KiCad conductor-current documentation, **no displayed date in the retained evidence**, describes use of Brooks/Adam fits to IPC-2152 data. The retained official description explicitly treats internal/external thermal behaviour differently from the old fixed coefficient split. Plane proximity, copper distribution, board thickness and environment alter the result. The exact documentation URL’s class-level destination should be checked before using it as a permanent implementation reference; the registered official extract supports the algorithm description. [19]

Measured-data discussions, including the retained **20 February 2020** treatment of **44 IPC-2152 data points**, support a contextual thermal model, not an unqualified claim that every IPC-2221 internal result is conservative or that every article entry fails IPC-2152. A complete primary-chart, condition-matched IPC-2152 audit of all 20 entries was **not established (C)**. [20][21]

**Recommendation:** calculate with worst-case finished cross-section and the selected allowable temperature rise, record model and assumptions, account for pads/necks/vias, then validate high-current designs thermally. Do not silently treat a calculator result as a manufacturing minimum or a guaranteed safe current.

## Holes, Solder Mask, Legend and KiCad Checks

**Make these separate checks with explicit process selections.** Source for the numeric JLCPCB entries: capabilities, **no displayed date**. [2][2]

| Check | Published value / condition | Implementation consequence |
|---|---|---|
| Mask pad/opening ratio | 1:1 after June 2025 LDI upgrade | Zero nominal expansion can be permitted; does not imply zero registration tolerance |
| Opening to neighbouring trace | ≥0.09 mm | Check opening geometry against unrelated copper |
| 1 oz mask bridge: green/red/yellow/blue/purple | 0.10 mm listed minimum pad spacing | Preserve source wording; obtain explicit agreement if treating it as guaranteed final web |
| 1 oz mask bridge: black/white | 0.13 mm | Color-dependent profile |
| 2 oz mask bridge, any color | 0.20 mm | Copper-dependent profile |
| Mask-filled via to other mask opening | ≥0.35 mm | Different from copper clearance; filled via ≤0.50 mm diameter |
| Filled and plated-over via | Listed diameter range 0.15–0.55 mm | Separate process from soldermask filling/tenting |
| Legend stroke / height | ≥0.15 mm / ≥1.0 mm | Check actual plotted geometry |
| Pad to legend | ≥0.15 mm | Do not substitute text bounding boxes alone |
| Through-hole size tolerance | +0.13/−0.08 mm | Mechanical fit requires worst-case hole sizing |

**Aspect ratio is a process qualification, not a universal fixed rule.** JLCPCB’s retained guidance gives comfortable through-hole ranges around **6:1–8:1**, a **10:1** example limit, while separate HDI guidance advertises mechanically drilled capability up to **16:1** and blind-via thickness/diameter no greater than **1:1**. These are not interchangeable product promises. Würth’s retained design guide, **March 2025**, identifies **10:1 through-hole** and approximately **0.8:1 blind-via** guidance. The full service/stackup and denominator—drill versus finished hole—must accompany any limit. The exact IPC-2226 primary provision and complete IPC-2222 ratio table were not verified. [25][26][27]

The requested dated JLCPCB help/news corpus was not preserved with sufficiently complete source URLs and dates to support an exhaustive change ledger. Likewise, an independently confirmed mask registration tolerance was not established. In particular, **do not infer ±0.02 mm registration from the 1:1 capability claim**. [2][28]

For software behaviour, use the official KiCad 9 PCB Editor manual and KiCad 10 PCB Editor manual, **no displayed page dates in the retained web evidence**. Their documented checks include track width/clearance, annular width, minimum drill, hole-to-hole, edge clearance, mask-related violations and text/legend checks, with version-dependent options and severities. Custom-rule concepts include **annular_width**, **physical_hole_clearance**, **silk_clearance** and mask-bridge constraints. Board-wide minimum constraints act as floors; a net class is not a substitute for the global fabrication floor. [22][23][24]

**Not verified:** exact clean-install numeric defaults for every KiCad 9 and 10 manufacturing constraint. Do not label a third-party JLCPCB preset as a KiCad default. A DRC pass also does not establish copper-weight-dependent etch yield, hole plating quality, press-fit fit, current-temperature performance, registration yield or reflow warpage. These need profile logic, additional analysis or supplier qualification, not just ordinary copper connectivity checks.

## Copper Balance and Warpage

**Use symmetry and density analysis as risk indicators; use measured bow/twist as an acceptance requirement.** The numbers describe different things. A board may have similar total copper percentages on paired layers yet have strongly asymmetric local copper and thermal behaviour. A local-density checker therefore needs both a declared spatial window and a stackup-aware pairing model; no universal window or threshold was established here. [31][32]

The IPC-6012EA aerospace addendum, **October 2021**, provides a **0.75%** bow/twist requirement unless otherwise specified and identifies unbalanced construction as requiring agreement. That is addendum-specific evidence; it must not be relabeled as the complete base E/F requirement. Eurocircuits bow/twist guidance, **1 April 2021 in the retained evidence**, reports **0.75% for SMT boards and 1.5% otherwise**, in the delivered-board context. Neither figure is a universal hot-reflow coplanarity guarantee. [29][30]

The retained measurement papers supply useful counterexamples to simplistic percentage rules:

- A **2016** study reports that **100/0 copper distribution** produced approximately **2–4 times** the warpage of **100/50** under its tested construction and heating conditions. It supports balancing, not a universal “50% copper everywhere” requirement. [31]
- An **iNEMI 2020** study used **≤10% copper balance** and **≥95% solid outriggers** as experimental design conditions. Those conditions are not evidence that IPC requires ≤10% imbalance. [32]
- A retained **2016 SMTA** case reduced measured warpage from **2,913 µm to 738 µm** using matched outriggers, and discussed outrigger area around **100–120%** of image area. It demonstrates panel-design leverage, not a general board-level density rule. [33]

The original paper URLs and complete bibliographic/measurement conditions are **not reproduced reliably in the retained material available for this report**. Consequently these results should not become hard-coded production acceptance thresholds. This is an explicit limitation against the requested per-statement URL requirement.

**Not found/verified (C):** a primary IPC requirement prescribing a universal 50/50 copper split, a universal 10% density difference, a fixed local window size, or a transferable numeric law converting local copper density into plating-thickness loss. Plating studies establish that bath chemistry, current density, agitation and aspect ratio affect throwing power; they do not alone establish a layout density limit. [34][35]

**Developer recommendation:** report paired-layer/global and local density maps as warnings, preserve stackup symmetry, and let the fabricator control panel thieving and compensation. For sensitive assembly, specify the temperature, support conditions, measurement method and allowed hot warpage separately from incoming room-temperature bow/twist. Do not add arbitrary balancing copper without electrical review.

## Synthesis

**The decision is to implement a versioned, conditional fabrication contract—not one universal “manufacturable PCB” preset.** Three dimensions must stay independent: **nominal CAD geometry**, **worst-case finished geometry**, and **finished-board acceptance**. A fourth, **thermal/mechanical performance**, cannot be proved by ordinary geometric DRC. [2][3][19][29]

### Contradictions and their disposition

| Conflict | Best-supported disposition | Class / remaining uncertainty |
|---|---|---|
| Article 5/5 mil versus capability 4/4 mil for 1–2-layer 1 oz | Use capability for the process minimum; wider article advice can be a house target | A capability / B article; no complete historical change log |
| Generic 3.5/3.5 mil versus layer/copper-specific rules | Permit only the qualifying multilayer 1 oz profile | A; local BGA exceptions need separate scope |
| Article drill simplification versus 0.15 mm and conditional 0.10 mm capability | Select by layer count, thickness, finish and service | A; “microvia” terminology alone is insufficient |
| Article small ring values versus PTH 0.18/0.25 and 0.15/0.20 | Distinguish via from component PTH and minimum from recommendation | A capability; exact via-pad profile still needs explicit confirmation |
| Class 2 breakout acceptance versus a positive nominal design ring | Use positive process design allowance; breakout is not a routing target | B exact IPC interpretation pending licensed-text check |
| Article current widths versus IPC-2221 relation | Use calculated/model-qualified widths and finished cross-section | Derived from cited equation; IPC-2152 context remains necessary |
| Zero mask expansion versus nonzero registration risk | 1:1 is nominal artwork permission, not perfect registration | A capability; numeric registration tolerance unverified |
| 10:1 versus 16:1 through-hole aspect ratio | Separate standard and qualified advanced services | B guidance; supplier/order confirmation required |
| “≤10% copper balance” versus IPC bow/twist | Treat first as process/experimental guidance, second as acceptance under stated scope | A experimental observation; universal density threshold C |

Capability/article sources and dates are those identified above; table dispositions are analysis, not additional manufacturer promises. [2][2][2][2][1][25][26]

### Ranked developer findings

1. **Version fabrication profiles and their conditions — A.** Store source URL, page date or “no date,” retrieval date, units, layer count, copper basis, finish, thickness and exceptions. **Largest uncertainty:** undated pages can change without a public revision log.
2. **Separate hard minimums from preferred targets — A + derived policy.** Implement the published +0.07/+0.05 mm PTH-ring margins and +0.07 mm PTH-track preference where applicable. **Largest uncertainty:** a minimum is not a yield guarantee.
3. **Model holes by feature and measurement basis — A.** Via, PTH, NPTH, press-fit and laser blind via need distinct checks. **Largest uncertainty:** finished-hole versus drill basis in external supplier data.
4. **Budget finished cross-section — A + calculation.** JLCPCB’s −20% width allowance alone implies a 1.25× nominal factor. **Largest uncertainty:** actual minimum finished copper and trace shape.
5. **Replace the article’s current table — B/derived, supported by official KiCad model description.** Use an identified thermal model and explicit assumptions. **Largest uncertainty:** heat spreading and enclosure conditions.
6. **Do not encode IPC Class 3 from a blog summary — B/C.** Review licensed E/F, B/C and relevant sectional/addendum text. **Largest uncertainty:** revision-specific exceptions and acceptance details.
7. **Use mask-color/copper and plotted-legend checks — A.** Do not equate zero nominal expansion with zero registration error. **Largest uncertainty:** final guaranteed mask-web and registration capability.
8. **Treat KiCad DRC as one checking layer — A.** Add process, thermal, density and qualification checks outside basic geometry. **Largest uncertainty:** exact 9/10 defaults and version-specific rule behaviour.
9. **Keep copper balance advisory until qualified — A experimental / C universal threshold.** Couple density reporting to panel and hot-warpage requirements. **Largest uncertainty:** transferability across laminate, stackup and assembly cycles.

**Verification boundary:** this report establishes a useful JLCPCB conditional geometry baseline and identifies major article contradictions. It does **not** deliver a complete six-vendor 0.5/1/2/3/4 oz inner/outer tolerance inventory, a licensed IPC revision-by-revision audit, a condition-matched IPC-2152 audit of every article cell, exact KiCad default values, or reproducible URLs and full dates for every retained paper/help-page claim. Those items remain explicitly unverified and must not be silently promoted into production rules.

## References

1. *PCB Design Rules and Guidelines: A Full Best Practices Guide*. https://jlcpcb.com/blog/pcb-design-rules-best-practices
2. *PCB Manufacturing & Assembly Capabilities - JLCPCB*. https://jlcpcb.com/capabilities/pcb-capabilities
3. *PCB Via Size and Pad Size Guidelines | Zach Peterson | Blog | Altium*. https://resources.altium.com/p/pcb-size-and-pad-size-guidelines
4. *IPC-2221B Generic Standard on Printed Board Design 2 Working Draft June 2007*. http://www.sl-pcb.net/Upload/DownLoad/PCBdesign%20principle_16030316524806.pdf
5. *IPC-6012E - Qualification and Performance Specification ...*. https://www.electronics.org/TOC/IPC-6012E-toc.pdf
6. *IPC-2221B Generic Standard on Printed Board Design - Table of Contents*. https://www.electronics.org/TOC/IPC-2221B.pdf
7. *btc_index*. http://www.cat-test.info/web_files/btc.pdf
8. *Reliability of Mis-registered HDI Plated Through Holes*. https://www.electronics.org/system/files/technical_resource/E10%26S32_03.pdf
9. *Design Rules Poster BASIC EN*. https://www.we-online.com/files/pdf1/design-rules-poster-basic-cbt-en.pdf
10. *BASIC Design Rules - englisch*. https://www.we-online.com/files/pdf1/basic-design-rules-0423-cbt-en.pdf
11. *PCB Capabilities - Custom PCB Prototype the Easy Way - PCBWay*. https://www.pcbway.com/capabilities.html?sa=X
12. *OSH Park Docs ~ Services ~ Fabrication Services*. https://docs.oshpark.com/services/
13. *PCB order details - Eurocircuits*. https://www.eurocircuits.com/pcb-services-overview-notes
14. *OSH Park Docs ~ Services ~ 2 Layer 2oz 0.8mm Service*. https://docs.oshpark.com/services/two-layer-hhdc
15. *Manufacturing tolerances - PCB Prototype the Easy Way - PCBWay*. https://www.pcbway.com/pcb_prototype/PCB_Manufacturing_tolerances.html
16. *Ordering Parameter Instruction - What is the Min Track/Spacing for 1oz./2oz./3oz. Copper weight*. https://www.pcbway.com/helpcenter/ordering_parameter_instruction/What_is_the_Min_Track_Spacing_for_1oz__2oz__3oz__Copper_weight_.html
17. *PCB Trace Width Calculator (IPC-2221 & IPC-2152) | Evertech*. https://evertechinc.com/tools/pcb-trace-width-calculator
18. *How to Choose PCB Trace Width for Current (IPC-2221 vs IPC-2152) | KEMI Docs*. https://www.kemi.team/en/docs/pcb-trace-current
19. *Detailed Description*. https://docs.kicad.org/doxygen/namespaceTRACK__WIDTH__CALCULATIONS.html
20. *Internal Trace Temperatures; More Complicated Than We Think | 2020-02-20 | Signal Integrity Journal*. https://www.signalintegrityjournal.com/articles/1596-internal-trace-temperatures-more-complicated-than-we-think
21. *IPC 2221 vs. 2152: The Truth About PCB Trace Current Ratings | Altium*. https://resources.altium.com/p/ipc-2221-vs-2152-truth-about-pcb-trace-current-ratings
22. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
23. *PCB Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
24. *PCB Editor - docs.kicad.org*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.pdf
25. *Why Via Aspect Ratio Is Critical for PCB Reliability*. https://jlcpcb.com/blog/via-aspect-ratio-critical-pcb-reliability
26. *JLCPCB HDI PCB Capabilities & FAQ Guide*. https://jlcpcb.com/help/article/hdi-pcb-capabilities-faq?nc=1
27. *WEdirekt Design Guide*. https://www.wedirekt.com/web/cms/content/_files//pdf1/basic_design-guide_110325_en_web.pdf
28. *Solder Mask Expansion Rules: Prevent PCB Assembly Defects*. https://jlcpcb.com/blog/pcb-solder-mask-expansion-guide
29. *Automotive Applications Addendum to IPC-6012E ...*. https://www.electronics.org/TOC/IPC-6012EA_TOC.pdf
30. *Bow and Twist on a PCB - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/understanding-manufacturing-tolerances-on-a-pcb/bow-and-twist-on-a-pcb/
31. *Board Warpage during Reflow Soldering*. https://www.electronics.org/system/files/technical_resource/E39&S11_03%20-%20Lars%20Bruno%20UPDATED.pdf
32. *Impact of PCB Manufacturing, Design, and Material to PCB Warpage*. https://thor.inemi.org/webdownload/2020/APEX2020/Warpage_ACaputo-paper.pdf
33. *MULTI-FACETED APPROACH TO MINIMIZE PRINTED CIRCUIT BOARD WARPAGE IN BOARD ASSEMBLY PROCESS*. https://www.circuitnet.com/pdf/Mutli-Faceted_Approach_Minimize_Printed_Circuit_Board_Warpage_Board_Assembly_Process_smta.pdf
34. *High Throw DC Acid Copper Formulation for Vertical Continuous Electroplating Processes*. https://electronics.macdermidenthone.cn/application/files/6014/9865/4437/High_Throw_DC_Acid_Copper_Forumlation_for_Vertical_Continuous_Electroplating_Processes_-_IPC_2017.pdf
35. *Via Fill and Through Hole Plating Process with Enhanced TH Microdistribution*. https://www.electronics.org/system/files/technical_resource/E41%26S01_03%20-%20Maria%20Nikolova.pdf
36. *IPC - ia600602.us.archive.org*. https://ia600602.us.archive.org/16/items/ipc_20220718/IPC-2222%20eng_text.pdf
