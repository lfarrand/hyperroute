# PCB Layout Checks: Commercial Coverage and KiCad Gaps

## Executive Summary

- **Commercial checking is not one mechanism**: **(a)** Cadence separates user-limit layout constraints, estimated/simulated electrical constraints, and fabrication/assembly/test checks. A geometric parallelism pass is not a maximum-crosstalk signoff. → Keep geometric screening and physical analysis separate. [2]
- **Several requested KiCad checks already exist**: **(a)** KiCad **10.0** documents `via_count`, `min_resolved_spokes`, differential-pair gap and differential-pair uncoupled-length constraints. → Do not implement these as supposedly missing features; extend their scope where necessary. [3] [3]
- **Package spacing is process-specific**: **(a)** Cadence’s DFA package matrix accepts four orientation-dependent distances in design units. Its example `10:12:20:21` is not a universal manufacturing limit. → Store assembler profiles and geometric-envelope definitions. [1]
- **Return-path checking is a substantive opportunity**: **(a)** Cadence documents reference-net/layer, allowable-gap and stitching-via constraints. TI explains why a route crossing a ground split can create a large return loop. → Inspect actual reference copper, not merely layer names. [2] [24]
- **Blanket thermal relief on vias is contradicted**: **(a)** IPC-2221’s public 1998 text addresses holes subject to soldering in large conductor areas; MPS explicitly advises direct copper connections, without relief, for thermal vias. → Distinguish soldered terminals, thermal vias and power/stitching vias. [28] [20]
- **MLCC edge clearance is not a universal number**: **(a)** Murata gives **10 mm or more as an example** near edges, screws and connectors. → Treat this as a vendor/process warning zone, not a guaranteed fracture-prevention boundary. [13]
- **Mixed-value decoupling can be worse**: **(a)** published measurements comparing **1 nF + 82 pF** with equal-value capacitors show anti-resonance; TI also cautions against indiscriminate value mixing. → Check mounted PDN impedance rather than rewarding capacitor-value diversity. [31] [32]
- **Flatness limits do not establish copper-balance limits**: **(a)** historical IPC-2221 limits are **0.75%** bow/twist for SMT boards and **1.5%** for other boards, under its stated conditions. **(c)** A universal copper-imbalance percentage and measurement window were not verified. → Report copper distribution separately from warpage acceptance. [28]

**Evidence classes:** **(a)** confirmed in a primary source, including a manufacturer’s own recommendation or experimental paper; **(b)** a single-author explanation/example or secondary attribution, not established as a general requirement; **(c)** not found or insufficiently verified. An **(a)** vendor recommendation is not automatically an IPC requirement. “Not verified” is not proof of absence.

**Coverage limitation:** This is a qualified, partial assessment. It resolves the principal check-versus-analysis distinctions and several important contradictions, but not every requested standards table, current licence entitlement or experimental parameter. Missing deliverables are identified explicitly rather than filled with presumed industry rules.

The starting article is EMA, 3 February 2025; it is not summarized here. Product baselines are the OrCAD X DesignTrue DFM Rules Guide, v23.1, Cadence Constraint Analysis, 24 February 2025, and KiCad PCB Editor manual, version 10.0. Patch-by-patch verification of every KiCad 10.0.x release was not completed.

## 1. Commercial Automatic Checks Versus KiCad 10

**The decisive distinction is configurable DRC versus electrical analysis versus engineering review.** Cadence’s Constraint Manager compares applicable results against user constraints; some results require simulation. DesignTrue adds fabrication, assembly and test rules. None of these facts establishes a universally correct default number. **(a)** Sources: Constraint Analysis, 24 February 2025; DesignTrue guide, v23.1. [4] [1]

Source abbreviations used in the table:

- **EC:** Cadence electrical-constraint explanation, publication date not established in the retained evidence.
- **DFM23:** Cadence DesignTrue rules guide, v23.1.
- **K10:** KiCad PCB Editor manual, 10.0.

Each table row inherits these URLs and versions. A KiCad entry marked **(c)** means no equal check was established in the documented rule catalogue—not that a plugin could not provide one.

| Requested check | Commercial mechanism and evidence class | KiCad 10.0 comparison |
|---|---|---|
| Parallelism | **(a)** Electrical geometric constraint with user length/gap limits. Detailed aggregation semantics below are **(b)** historical community evidence. EC. | **(c)** No documented unrelated-net parallel-run budget. Differential-pair coupling rules are not equivalents. |
| Maximum crosstalk | **(a)** Estimated/simulated SI constraints: `Max Xtalk` for combined aggressors; `Max Peak Xtalk` for a single aggressor. EC. | **(c)** No documented integrated NEXT/FEXT noise-budget check. |
| Return path | **(a)** User constraints include reference nets/layers, allowable reference gaps and stitching-via distance. EC. | **(c)** No documented reference-copper return-path continuity DRC. Ordinary connectivity is insufficient. |
| Reference plane | **(a)** Reference-net/layer constraints support electrical checking. EC. | **(c)** No documented equal adjacency or split-crossing check. |
| Impedance | **(a)** Electrical target/tolerance constraint; stackup-dependent extraction or analysis is required. EC. | **(c)** No documented routed single-ended impedance-tolerance DRC. Width rules and an impedance calculator are not equivalent. |
| Coupled length | **(a)** Electrical coupling/parallel-length constraints exist; the precise requested single-ended scope was not fully verified. | **(a)** `diff_pair_uncoupled` exists. **(c)** No equal unrelated-single-ended coupled-length budget established. |
| Stub length | **(a)** Electrical wiring constraint with user limit. EC. | **(c)** No documented electrical branch-stub maximum. `track_segment_length` checks individual geometric segments, not branch topology. |
| Maximum via count | **(a)** User electrical routing limit. EC. | **(a)** `via_count`, minimum/maximum per matched **net**. This is not necessarily the same as a pin-pair route budget. |
| xNet through a series part | **(a)** Extended-net topology can span series components. It is topology infrastructure, not itself a physical violation. Exact present-day entitlement is **(c)**. | **(c)** No equal series-component-spanning electrical-net check verified. Ordinary net length does not automatically cross a resistor. |
| Package-to-package spacing | **(a)** DFA package-pair matrix with orientation-dependent user minima. DFM23. | **(a)** `courtyard_clearance` and custom conditions can express pair-dependent courtyard clearances. **(c)** Not an equal native side/edge-oriented body matrix. |
| Component to board edge | **(a)** PLACE_BOUND-to-DESIGN_OUTLINE and separate cutout checks. DFM23. | **(a)** `physical_clearance` can compare courtyard/physical geometry with `Edge.Cuts`. `edge_clearance` is copper-to-edge, not body clearance. |
| Test-point access / testprep | **(a)** DFT checks point-centre distances to outline, cutout, silkscreen and other test points. Complete testprep allocation/coverage behaviour is **(c)**. DFM23. | **(c)** No equal documented fixture-probe access/coverage engine. Generic geometry can implement portions. |
| Thermal-relief connection count | **(a)** DesignTrue includes thermal-connection fabrication checks; exact selected-rule semantics matter. | **(a)** `min_resolved_spokes`, values **0–4**, checks connected pad spokes; incomplete thermal relief is reportable. |
| Copper balance | **(c)** A named automatic balance rule, its area window and threshold were not verified. | **(c)** No documented equal copper-balance/warpage check. |
| Acid trap | **(a)** DFM23 includes an acid-trap minimum-angle rule with user limit. | **(c)** No documented equal copper-polygon acid-trap detector. A track-angle rule does not inspect all zone/junction geometry. |
| IR drop | **(a)** Cadence describes dedicated power-integrity/IR-drop analysis, not ordinary connectivity DRC. Exact current licence entitlement is **(c)**. | **(c)** No documented integrated DC-network/IR-drop signoff equivalent. |
| Symmetrical stackup | **(a)** A design recommendation, qualified by SI trade-offs. **(c)** A named automatic symmetry DRC was not verified. | **(c)** No documented built-in symmetry DRC; suitable for a separate stackup audit. |

The strongest directly verified KiCad distinctions are its **per-net** via count, **designated differential-pair** coupling checks and actual connected pad-spoke count. Its `physical_clearance` includes courtyard and physical-layer objects, with `Edge.Cuts` treated as present on all layers. These can support useful checks without changing the DRC engine. **(a)** K10. [3] [3] [3]

**DFA geometry needs an explicit mapping.** DFM23 uses DFA_BOUND for body analysis, falling back to PLACE_BOUND; its component-outline check specifically uses PLACE_BOUND. The package matrix accepts `SS:EE:SE:ES`—side-to-side, edge-to-edge and the two mixed orientations. Therefore a courtyard-only implementation cannot silently claim identical commercial behaviour. **(a)** DFM23. [1]

**Product tier:** DFM23 distinguishes **Core** and **Extended**, with Extended associated with higher Allegro offerings. The inspected DFA and DFT sections are explicitly **Core**. **(c)** A complete current OrCAD X Standard/Professional and Allegro X licence matrix for every electrical and analysis feature was not verified. Shared-manual inclusion is not proof of licence entitlement. [1] [1] [1]

## 2. Crosstalk Between Unrelated Single-Ended Nets

**A geometric rule can screen coupling; it cannot establish a universal noise limit.** Gap, reference-plane distance, parallel length, rise time, terminations and aggressor count all matter. The retained examples do not establish a universal “3W” or dielectric-height rule.

| Published example | Conditions and result | Classification and limitation |
|---|---|---|
| Width-based spacing | **50 Ω FR-4, εr = 4, 5 mil traces**: **2W edge gap ≈1.9% NEXT**; **3W ≈1.0% microstrip / 0.57% stripline**. | **(b)** Bogatin worked example, 2010; not an IPC limit. Complete stackup and rise-time conditions were not established in the retained excerpt. |
| Parallel-length sweep | ADS simulation: **4 mil width, 4 mil gap, 0.3 ns rise**; **500/1000/1500/2000 mil** lengths give **16/30/44/58 mV**. | **(a)** Published simulation, date not verified here. Full dielectric geometry and stimulus amplitude were not recovered; do not transfer the table directly. |
| Gap sweep | At **2000 mil** in the reported setup, gaps **1W/2W/3W** give **58/35/22 mV**. | **(a)** Simulation demonstrates reduction, not elimination, at 3W. |
| Saturation example | **0.1 ns** linear rise, **εeff = 2.64**: microstrip saturation length **295 mil**; **100 mil** yields about **33.9%** of saturated NEXT. | **(b)** Signal Integrity Journal analytical example, 2022. Saturation is not an acceptance criterion. |

These figures are grounded in the retained book, simulation paper and analytical article respectively. Their exact source URLs were not preserved in the available evidence summary, so the requested URL-per-statement requirement is **incomplete for this table**; the values should be treated as leads rather than production defaults. [7] [8] [9]

**(b) Saturation screening:** the last example is consistent with

\[
L_{sat}\approx\frac{v_p t_r}{2},\qquad v_p\approx\frac{c}{\sqrt{\epsilon_{eff}}}.
\]

This is the round-trip criterion for NEXT growth in the assumed coupled-line model. Use the source’s rise-time convention, not clock period. It is not a general FEXT law and does not include arbitrary reflections or terminations. **(c)** A universally valid numerical gap-to-dielectric-height ratio was not verified. [9]

**(b) Allegro parallelism:** a historical **Allegro 16.2** community explanation describes up to **four length:separation pairs**, aggregating coupled length by separation bucket and producing violations against the configured limits. It also discusses a **Z-axis audit**, dielectric separation thresholds and shielding-layer effects. Consequently, “same-layer only” is not an adequate description of all configurations. However, that source also reports apparently inconsistent Z-axis behaviour and is not proof of a current defect. **(c)** Current exact “tandem” versus “broadside” terminology, aggregation equations, defaults and licence availability remain unverified. The exact historical thread URL was not retained in the available summary. [10]

**False alarms and missed cases:** the historical discussion supplies an implementation-specific warning about Z-axis interpretation. Beyond that, the following are engineering implications rather than measured false-positive rates: width-only screening can overflag short, well-referenced segments, while missing broadside coupling, multiple aggressors and reference-plane discontinuities. A useful checker should expose the assumed references, overlap, gap, rise time and aggressors rather than emit an unexplained “3W violation.”

**(c) Requested validated closed form remains incomplete.** A 2003 microstrip paper reports maximum deviations of approximately **12.59% NEXT / 12.78% FEXT**, and **8.02% / 6.22% RMS**, in one spacing comparison. A separate NIST comparison reports agreement within about **2 dB below 3 GHz** for its structures. Those accuracy statements cannot legitimately be attached to a different textbook equation. A complete, reproducible closed-form model for **both microstrip and stripline**, including definitions, applicability domain and stated error, was not verified here. [5] [6]

## 3. Assembly Spacing, Board Edges and Ceramic Capacitors

**Specify the controlling envelope before specifying clearance.** Body gap, pad gap, courtyard excess, rework access and conveyor margin are not interchangeable. **(a)** Cadence’s DesignTrue guide, v23.1 supplies configurable geometry checks, not a universal package-spacing specification. Its `10:12:20:21` example is in **design units**. [1]

**(a) Assembler-specific numbers exist.** Bittele’s DFA guidelines, available in the 2025 material but with revision date not verified, contain a package-pair matrix measured between **pads or bodies, whichever is closer**, and **125 mil (3.175 mm)** component-to-board-edge guidance. JLCPCB’s SMD spacing capability page, undated in the retained evidence, provides another package-dependent table in **mm [mil]**. These are process profiles, not interchangeable IPC requirements. [11] [12]

**(c) The requested complete package-pair comparison was not verified.** A reliable numeric table for chip–chip, chip–IC, IC–connector, BGA rework and tall–short spacing, with an unambiguous envelope for every entry, is not available from the retained excerpts. Likewise, no current primary IPC-7352 table was verified. Secondary references attribute **0.10/0.25/0.50 mm per-side courtyard excess** to IPC-7351 density levels, but edition, component-family and size exceptions prevent confirming that sequence as a universal IPC rule. It should not be hard-coded as one.

**(a) Tall-component checks are configurable.** DFM23 asks the user to define the minimum height qualifying a component as “tall”; it similarly defines high-pin-count and large-via thresholds. The existence of these fields does not establish a universal tall-to-short gap. For automated placement, retain height, access direction and rework envelope separately from the courtyard. [1]

### Ceramic-capacitor placement

| Vendor | Supported recommendation | Numeric coverage and uncertainty |
|---|---|---|
| Murata | **(a)** Keep away from edges, screws and connectors; orient appropriately relative to board separation and use stress-reducing layout/slits. | **10 mm or more**, explicitly an example in 2012 guidance—not a universal safe distance. |
| TDK | **(a)** Avoid depaneling/screw-induced flex; use flex-crack countermeasures. | **(c)** No universal distance for the requested edge, slot, hole and connector cases verified. |
| Samsung | **(a)** Follow recommended MLCC major-axis orientation relative to dividing lines and avoid screw-hole stress. | **(c)** No universal numeric offset verified. |
| Kyocera AVX | **(a)** Placement depends on depaneling method; guidance differentiates push-back, slits, V-grooves and perforations. | **(c)** No single transferable clearance for all methods verified. |
| KEMET | **(b)** A NASA report attributes flex/cracking measurements to KEMET. | **(c)** A primary KEMET edge/slot/hole/connector distance table was not verified. |

Dates/versions retained are **Murata 2012**, **Murata 28 June 2013**, an undated **TDK flex-crack FAQ**, a **Samsung ceramic-capacitor catalog** of unverified edition, an undated **Kyocera safety application guide**, and **NASA 2019**. Exact URLs for these particular excerpts were not preserved in the available summary; this is another explicit shortfall against the requested source format. The evidence supports the conditional recommendations, not a complete five-vendor numeric comparison. [13] [15] [16] [17] [14] [18]

**Measurements must retain specimen conditions.** **(a)** Murata’s 2013 discussion includes FEM on **1.6 mm FR-4** and compares slit layouts; 2012 guidance gives process-strain examples of **500 µstrain** for life-affecting applications and **1000 µstrain** for consumer applications. These are management recommendations, not universal fracture thresholds. **(b)** NASA’s account of KEMET work reports rapidly increasing cracking for **1206 MLCCs**, **1.6 mm FR-4**, **90 mm span**: roughly **0.01% at 1.84 mm deflection**, **0.1% at 2.2 mm**, **1% at 2.25 mm**, and **10% at 2.56 mm**. Fixture deflection must not be converted directly into an edge-distance rule. [15] [13] [18]

**Recommendation:** model V-scores, routed edges, slots, screws and connector insertion forces as distinct stress sources. A two-dimensional edge gap cannot certify assembly strain.

## 4. Thermal Relief and High-Current Vias

**Relief for solderability and direct connection for heat transfer solve opposite problems.** A blanket instruction to relieve vias is therefore unsafe without identifying the via’s function.

**(a) IPC does not establish blanket via relief.** The public IPC-2221, February 1998 discusses relief for **holes subject to soldering in large conductor areas**. This supports solderability relief for applicable component connections, not a requirement to relieve every stitching or power via. **(a)** The retained **MPS thermal-design note, 2022**, explicitly advises **no thermal relief on thermal vias** and direct connection to copper. Its exact URL was not retained in the available summary. **(c)** A primary IPC-7351 requirement to relieve stitching/power vias was not verified. [28] [20]

**(a) A numerical example is not an ampacity specification.** SynQor’s *Thermal & Reliability Study on High Current Thermal Vias & Output Pins*, **application note 00-08-01, Rev.03, 31 July 2001**, analyzes a **60 A**, **four-spoke** connection. With **2 oz copper**, **25 mil spoke width**, **15 mil length**—aspect ratio **0.6**—the predicted spoke heating is about **0.12°C**. A more restrictive **1 oz**, aspect-ratio **2** example predicts about **5.36°C**. These are geometry/model-specific results, not proof that an arbitrary via carries 60 A or each arbitrary spoke carries 15 A. The exact source URL was not retained in the available summary. [19]

**(c) Universal spoke count, width and total-copper limits as a function of current were not verified.** A meaningful check needs actual spoke length, finished copper thickness, neck-downs, connected layers, allowable temperature rise and surrounding heat spreading. Total spoke cross-sectional area alone does not establish the thermal boundary conditions.

**(a) KiCad already checks connected spokes.** The KiCad 10.0 manual documents `min_resolved_spokes` with values **0–4**; its example requires all four spokes to connect. This is a connectivity/solderability safeguard, not via-barrel current or temperature analysis. [3] [3]

**(b) Equal sharing has only conditional support.** A retained simulation article uses a **120 × 16 mm** board, **200 mil, 2 oz traces**, **14 A**, and **10 mil vias with 1 oz plating**. Its author concludes that equal vias in the tested arrangements share current approximately equally. The article’s date and exact URL were not preserved. It does not establish equal sharing for arbitrary arrays. [21]

**(c) Two requested deliverables remain unresolved:** an IPC-2152 single-via current limit with complete barrel/plating/length/thermal conditions, and a specific primary measured unequal-sharing counterexample. Engineering network reasoning predicts unequal currents when access resistance or temperature differs, but that is not the requested experimental evidence. For implementation, extract access and barrel resistances rather than assigning `total current / via count` unconditionally.

## 5. Reference Planes, Ground Splits and Stackup Balance

**Partition current paths; do not automatically split analog and digital reference copper.** The vendor guidance supports conditional grounding decisions, not a blanket split underneath arbitrary routing.

**(a) TI contradicts unconditional splitting.** *Grounding in mixed-signal systems demystified*, **TI Analog Applications Journal, 2Q 2013**, explains the enlarged return loop created by a signal crossing a split, recommends careful functional partitioning with a continuous plane, and discusses a return bridge where a split crossing is unavoidable. The retained TI material also explains why high-frequency return current follows the reference beneath the signal. The available source URLs include slyt499; exact mapping of all retained TI excerpts was not fully preserved. [24] [25]

**(a) ADI supports context-dependent treatment.** Analog Devices MT-031, 2009 distinguishes multi-card/backplane arrangements from a single mixed-signal PCB. It must not be read as universal permission to split beneath routes. Other retained ADI guidance distinguishes low-current mixed-signal devices, for which a solid plane is suitable, from systems with substantial digital current; its exact edition and URL were not established here. These sources qualify the advice according to current paths and device requirements. [22] [23]

| Geometry question | Useful automatic test | Evidence and limitation |
|---|---|---|
| Signal layer lacks an adjacent reference | Inspect ordered stackup, reference net, distance and actual copper coverage. | **(a)** Cadence documents reference-layer/net constraints. **(c)** A universal “ground beside every signal layer” DRC was not verified in either tool. |
| Route crosses a reference gap | Project the routed path/reference corridor onto actual copper; inspect transitions and allowable stitch distance. | **(a)** Cadence has return-path/reference constraints. **(c)** No equal documented KiCad 10 check established. |
| Adjacent signal layers use the same direction | Compare local projected segment orientations and overlap across the dielectric. | **(c)** A named, enforced same-direction rule was not verified in either tool; this is a proposed screen, not signoff. |

Product sources: Cadence electrical constraints, undated; KiCad manual, 10.0. [2] [3]

**(a) Symmetry is a qualified recommendation.** Retained **Cadence PDN guidance, 2020**, recommends a symmetric stackup where SI is not sacrificed, while acknowledging layer-count constraints. It does not prove that every signal layer needs a separate ground layer. Its exact URL was not retained in the available summary. **(c)** A named automatic symmetry DRC remains unverified. [26]

**(a) Flatness has numerical acceptance limits.** IPC-2221, February 1998 gives, unless otherwise specified, **0.75% maximum bow/twist for SMT boards** and **1.5% for other boards**, with panel provisions. Eurocircuits’ retained **2021** explanation describes bow relative to board length/width and twist using the diagonal and prescribed factor-of-two geometry. The associated IPC-TM-650 2.4.22C method concerns measured flatness, not local copper density. [28] [27]

**(c) Copper-imbalance percentages and areas were not established.** No verified universal IPC-6012/IPC-2221 top/bottom coverage difference, local window area or layer-ratio threshold was found. Symmetry and balanced construction are qualitative design guidance; they do not certify warpage. A checker should report copper coverage at explicitly defined scales and apply fabricator-supplied limits, without labelling an unsupported percentage “IPC compliant.”

## 6. Decoupling Values and Right-Angle Corners

**Neither mixed capacitor values nor a universal ban on 90° corners is a defensible electrical DRC by itself.** Frequency response, mounted parasitics and edge rate control the electrical outcome.

### Mixed-value decoupling

**(a) TI contradicts automatic value diversity.** Retained **TI BGA hardware guidance, 2019**, warns that different values can resonate unpredictably and recommends **0.1–0.2 µF** in small packages—**0402 or smaller** in that guidance—unless system data support another choice. This does not override a device’s bulk-capacitance requirements. Its exact URL was not preserved in the available summary. [32]

**(a) Measurements show the trade-off.** Retained **Clemson work, 2002**, compares equal **1 nF** capacitors with **1 nF + 82 pF**. The mixed pair shows anti-resonance between individual resonances; equal-value paralleling improves the measured transmission response by about **6 dB** above resonance in that arrangement. A smaller mixed capacitor can improve another band, including the discussion above **400 MHz**, without eliminating the intermediate penalty. Exact paper URL and full mounting geometry were not preserved, so this is not a universal frequency limit. [31]

**(b) A single-author measured example is similarly conditional.** **CompuPhase, 2023**, reports a mounted **100 nF** resonance near **21 MHz**, compared with a cited component-data value of **29.4 MHz**, and **100 pF** near **682 MHz**. Its **100 nF + 10 nF** combination helps near **100 MHz** but is worse near **50 MHz**. The exact URL was not retained. These numbers illustrate mounting dependence, not a portable acceptance band. [30]

**Engineering interpretation:** anti-resonance can occur when one mounted branch is inductive while another remains capacitive and damping is low. Whether the peak is unacceptable depends on ESR, ESL, planes, loads and target impedance. A checker should request or evaluate a PDN model—not classify every mixed pair as bad or every equal-value bank as good.

### Right-angle corners

**(a/b) The retained experiment does not justify a blanket ban.** A corner investigation dated **17 September 2000** uses an analytical **65 Ω**, **εr = 4.3**, **7 mil (0.18 mm)** trace example with about **0.014 pF** additional corner capacitance. It reports no measurable reflection in its **3 GHz** measurement setup and discusses significant discontinuity effects with very fast, approximately **15 ps**, edges/upper-GHz content. The analytical example and measurement setup must not be silently treated as an identical fully specified coupon. The exact paper URL was not preserved in the available summary. [29]

**(c) A universal onset frequency is not verified.** “No measurable effect in this 3 GHz setup” does not mean “no effect below 10 GHz for every board.” Corner dimensions, reference continuity and instrument sensitivity matter. The retained discussion also distinguishes emission tests without a proper RF return from well-referenced routing. These are not interchangeable experiments. [29]

**Recommendation:** support an optional style/manufacturing corner rule, but distinguish it from an electrical failure. KiCad angle constraints can enforce geometry; they do not calculate S-parameters. Return gaps and long close coupling should normally take priority over replacing every ordinary right-angle bend for presumed SI reasons.

## Synthesis

**Build process-aware geometry first, reference-aware screening second, and model-based prediction only with explicit assumptions.** The evidence separates three dimensions: directly countable geometry, process-dependent manufacturability, and model-dependent electrical/thermal behaviour. A single hard-coded rule set would obscure those distinctions.

The following findings are ordered by likely value to the automatic placer/router/checker developer. They are recommendations, not universal standards limits.

| Priority and finding | Evidence class | Numeric limit or configurable parameter, with conditions | Largest uncertainty |
|---|---|---|---|
| **1. Reference-copper continuity** | **(a)** basis | User reference net/layer, allowed gap and stitch distance; **no universal numerical gap** verified. | Actual return transfer through planes, capacitors and transitions. |
| **2. Assembler-profile placement** | **(a)** | Cadence has **four orientation distances** per package pair; Bittele edge example **125 mil**, under its DFA process. | Envelope definition, rework process and factory capability. |
| **3. Preserve existing thermal-spoke checks** | **(a)** | KiCad `min_resolved_spokes`: **0–4** connected pad spokes. | Count does not establish current or temperature capacity. |
| **4. Process-aware MLCC warnings** | **(a)** | Murata **≥10 mm example** near edges/screws/connectors; not a universal safe distance. | Board strain, package/termination and depaneling method. |
| **5. Unrelated-net coupling screen** | **(b)** numerical example | **3W edge gap ≈1.0% microstrip / 0.57% stripline NEXT** only for cited **50 Ω, εr=4, 5 mil** example. | Missing full stackup/rise-time conditions and multiple aggressors. |
| **6. Edge-rate-aware parallel-length screen** | **(b)** | `Lsat ≈ vp·tr/2`; **0.1 ns, εeff=2.64 → 295 mil** example. | Reflections, edge shape and FEXT applicability. |
| **7. Topology-aware via budgets** | **(a)** | KiCad `via_count` has user min/max **per net**; no universal maximum. | Net count versus route/pin-pair/xNet scope. |
| **8. Distinguish thermal vias from soldered terminals** | **(a)** | No universal ampacity; SynQor’s **60 A/four-spoke** example requires its **2 oz, 25 × 15 mil** geometry/model. | Access resistance, plating and array sharing. |
| **9. PDN model, not value-diversity rule** | **(a)** | Measured **1 nF + 82 pF** anti-resonance; no universal allowed value ratio. | Mounted ESR/ESL, bias and board/chip impedance. |
| **10. Stackup audit, not warpage certification** | **(a)** flatness; **(c)** copper threshold | Historical IPC-2221 **0.75% SMT / 1.5% other** flatness; no verified copper-imbalance percentage/window. | Panel construction, materials and thermal processing. |

The supporting product, manufacturer and experiment evidence is cited in the corresponding sections. The central implementation distinctions are directly supported by Cadence’s DFA/DFT definitions and KiCad’s versioned constraints. [1] [1] [3] [3]

**What remains unverified:** complete current licence/tier mapping; current tandem/broadside aggregation and false-positive behaviour; a reproducible closed-form microstrip-and-stripline crosstalk model with stated error; current primary IPC-7351/7352 tables; complete numeric package-pair/rework/tall–short tables with consistent envelopes; numeric distances from every named capacitor vendor for every mechanical feature; a primary KEMET placement-distance rule; universal IPC-2152 via ampacity; a primary unequal-sharing measurement; current-based universal relief dimensions; copper-balance limits and measurement windows; and a universal corner-effect onset frequency. Exact URLs or complete test conditions for several retained experimental/vendor excerpts are also missing. These are **(c)** gaps, not inferred negative facts.

**Decision:** use configurable, auditable profiles. Block on established geometric violations; warn on condition-dependent screening; require a model or explicit engineering waiver for electrical/thermal signoff. Do not turn incompletely verified reseller advice into hard-coded physics.

## References

1. *OrCAD X DesignTrue DFM Rules Guide*. https://create.goengineer.com/hubfs/gated_content/cadence-orcad-x-dfm-rules-guide.pdf
2. *Understanding Electrical Constraints in Allegro PCB Editor - Allegro X PCB Editor - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/58367/understanding-electrical-constraints-in-allegro-pcb-editor
3. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
4. *Constraint Manager User Guide - 05 - Constraint Analysis*. https://resources.pcb.cadence.com/constraint-manager-user-guide/05-constraint-analysis
5. *simple time-domain expressions for prediction of crosstalk ...*. https://www.jpier.org/ac_api/download.php?id=0206092
6. *Crosstalk between microstrip transmission lines - NIST*. https://nvlpubs.nist.gov/nistpubs/Legacy/IR/nistir5015.pdf
7. *Signal and Power Integrity—Simplified, Second Edition*. https://www.oldfriend.url.tw/article/SI_PI_book/Signal%20and%20Power%20Integrity%20-%20Simplified_2nd_Eric%20Bogatin_Prentice%20Hall%20PTR_2010.pdf
8. *Design of High Density PCBs with Far-End Crosstalk for Microstrip Lines as Measurement Index*. https://dl.acm.org/doi/fullHtml/10.1145/3508297.3508315
9. *Coupled Transmission Lines and Crosstalk | Signal Integrity Journal*. https://www.signalintegrityjournal.com/articles/2722-coupled-transmission-lines-and-crosstalk
10. *Help: How the Parallelism command works on Constraint Manager Allegro 16.2 - PCB Design - PCB Design & IC Packaging (Allegro X) - Cadence Community*. https://community.cadence.com/cadence_technology_forums/pcb-design/f/pcb-design/14389/help-how-the-parallelism-command-works-on-constraint-manager-allegro-16-2
11. *Rigid PCB Design For Assembly Guide*. https://www.7pcb.com/Upload_file/DFA_Guidelines.pdf
12. *Minimum Spacing Requirements for SMD Components*. https://jlcpcb.com/help/article/minimum-spacing-for-smd-components
13. *Strain Crack Mechanism and Preventive Measures for Multilayer Ceramic Capacitors | Murata Manufacturing Articles*. https://article.murata.com/en-global/article/strain-crack-mechanism-and-preventive-measures-for-mlcc
14. *Placement of the capacitor to printed wiring board | Safety Application Guide for Multilayer Ceramic Chip Capacitors| Capacitors | Products | Electronic Components & Devices | KYOCERA*. https://ele.kyocera.com/en/product/capacitor/ceramic/mlcc-handling/mounting-02
15. *What kind of layout helps prevent chip multilayer ceramic capacitors from cracking? | Murata Manufacturing Articles*. https://article.murata.com/en-us/article/layout-helps-prevent-chip-mlcc-from-cracking
16. *How can I help prevent flex cracking? | FAQ | TDK Product center*. https://product.tdk.com/en/contact/faq/capacitors-0089.html
17. *MULTILAYER CERAMIC CAPACITORS - samsungsem.com*. https://www.samsungsem.com/resources/file/global/support/product_catalog/MLCC_2512.pdf
18. *(PDF) Cracking Problems in Low-Voltage Chip Ceramic Capacitors*. https://nepp.nasa.gov/files/29931/NEPP-BOK-2018-Teverovsky-Paper-NEPPWeb-BOK-Cracking-MLCC-TN65668.pdf
19. *an_Thermal_Relief_Study.qxd*. https://s3.us-east-2.amazonaws.com/synqor/resources/an_PDF_Thermal_Relief_Study.pdf
20. *(PDF) Motor Driver PCB Layout Guidelines – Part 1*. https://media.monolithicpower.com/mps_cms_document/2/0/2019-motor-driver-pcb-layout-guidelines_part-1_r1.0.pdf
21. *Printed Circuit Design & Fab Online Magazine - How Many High-Current Vias Do We Need? (Fewer Than You Think)*. https://pcdandf.com/pcdesign/index.php/editorial/menu-features/17738-how-many-high-current-vias-do-we-need-fewer-than-you-think
22. *MT-031: Grounding Data Converters and Solving the Mystery of "AGND" and "DGND"*. https://www.analog.com/media/en/training-seminars/tutorials/MT-031.pdf
23. *What Are the Basic Guidelines for Layout Design of Mixed-Signal PCBs? | Analog Devices*. https://www.analog.com/en/resources/analog-dialogue/articles/what-are-the-basic-guidelines-for-layout-design-of-mixed-signal-pcbs.html
24. *Grounding in mixed-signal systems demystified, Part 2*. https://www.ti.com/lit/an/slyt512/slyt512.pdf?ts=1792937331263
25. *Grounding in mixed-signal systems demystified, Part 1*. https://www.ti.com/lit/an/slyt499/slyt499.pdf
26. *PDN Design Guidelines Guide | Cadence*. https://resources.system-analysis.cadence.com/view-all/2020-your-pdn-design-guide
27. *Bow and Twist on a PCB - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/understanding-manufacturing-tolerances-on-a-pcb/bow-and-twist-on-a-pcb/
28. *IPC-2221 - Massachusetts Institute of Technology*. https://snebulos.mit.edu/projects/reference/commercial/ipc-2221-1998.pdf
29. *corners-Japan.PDF*. https://montrosecompliance.com/wp-content/uploads/2025/02/corners-Japan.pdf
30. *Parallel Capacitors and the effect of Antiresonance*. https://www.compuphase.com/electronics/ParallelCapacitors_Antiresonance.pdf
31. *TU-PM-G-6: Decoupling Strategies for Printed Circuit Boards Without Power Planes*. https://cecas.clemson.edu/cvel/pdf/EMCS02-258.pdf
32. *General hardware design/BGA PCB design/BGA*. https://www.ti.com/lit/an/sprabv2/sprabv2.pdf?ref_url=https%3A%2F%2Fwww.ti.com&ts=1783649478882
