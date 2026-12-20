# Practical Electrical and Manufacturing Constraints for PCB Routing

**Report date: 16 December 2026.** Scope: additions to the supplied context, not a repetition of its existing features or rejected performance changes. **H** denotes dielectric distance to the relevant reference plane; **W** denotes trace width; **mil** is 0.001 inch. Values below are examples for the named devices and documents, not universal protocol requirements. “Hard” means a user-approved, fully specified rule; “cost” means a routing preference; “audit” means a post-route warning or analysis.

## Executive Summary

- **Distinguish geometry from electrical compliance:** Altium checks parallel-run geometry; Cadence distinguishes real-time DRC from simulated electrical results; Siemens passes DDR constraints between layout and HyperLynx analysis. Implement a similar separation, not a blanket “SI pass” badge. 80.0 81.0 84.0
- **Make return continuity visible:** detect traces over voids and reference-plane transitions; request a nearby suitable return connection. TI’s 2026-revised guidance and Altium’s stitching-via rule support checks, but not one universal distance. 108.0 110.0
- **Use calibrated coupling models, not 3W as a guarantee:** coupled-line models are fast enough for screening; NIST describes simplified estimation, while a field-solver cross-section provides a stronger reference. No general error bound for arbitrary PCB geometries was established. 94.0 98.0
- **Express topology and timing per endpoint:** DDR fly-by and pin-pair timing are graph and delay constraints; package delay, stackup, stubs and component-specific limits must be explicit. AMD’s 2026 DDR4/DDR5 values differ materially. 230.0 227.0 233.0
- **Check high-speed stubs geometrically:** TI’s USB hub guidance recommends **15 mil** maximum in its context; a separate PCIe Gen5 calculation illustrates the frequency-dependent resonance mechanism. Neither is a universal backdrill threshold. 243.0 242.0
- **Keep PI estimates conditional:** layout can approximate loop geometry, plane-pair capacitance and via resistance; target impedance and actual resonance require current-transient, component, package and regulator information. 200.0 201.0
- **Separate safety from ordinary DRC:** KiCad can check configured creepage and clearance, but does not choose the applicable insulation standard or operating conditions. IEC’s 2020 edition with its **2025 amendment** and vendor tables require an explicit insulation-coordination workflow. 140.0 144.0 159.0
- **Version fabrication profiles:** published limits differ by manufacturer, stackup and service; e.g. OSH Park’s two-layer **6/6 mil** trace/space and PCBWay’s stated **4/4 mil** standard capability are not interchangeable. 216.0 218.0

## Crosstalk and Coupled Traces

**Takeaway:** implement exact exposure geometry first and an explicitly bounded, calibrated electrical estimator second. A spacing rule is an input to analysis, not proof that a victim meets a noise budget.

Altium’s high-speed rule measures how long tracks remain within a specified separation and reports violations; its rule has particular scope and exclusions, so reproduce the documented semantics rather than assuming all nearby copper is counted. The SDK also describes a parallel-*segment* constraint, distinct from aggregation across a whole net. Cadence’s Constraint Manager separates real-time rule checks from simulation-derived SI and timing results. Siemens’ Xpedition/HyperLynx flow carries DDR constraints to layout and returns routed designs to analysis. This is evidence of workflow, not a claim that all three perform identical live field solving. 78.0 80.0 81.0 84.0

**Checkable rule.** Given chosen layers, reference planes, aggressor/victim net classes and edge-to-edge gap bins, intersect each segment pair’s projected parallel intervals; aggregate exposure length per victim and aggressor, avoiding duplicate counting at segment boundaries. For different layers, additionally test lateral overlap and the intervening reference geometry. Examples such as **3W** or **5W** are heuristics: specify whether the gap is edge-to-edge or center-to-center. An alternative vendor rule uses **3H**, not 3W; H and W are not interchangeable. Make a contractually specified gap or maximum coupled length **hard**; otherwise use exposure as a **cost** or an **audit**. A long parallel segment is not automatically worse in peak voltage in every termination and rise-time regime. 79.0 87.0

**Fast numerical model.** For a uniform pair of conductors over a known reference, calculate or tabulate the per-unit-length capacitance and inductance matrices, or even/odd impedances and velocities, for the actual microstrip or stripline cross-section. Solve the resulting multiconductor transmission-line equations for the finite coupled length, edge waveform and source/load impedances; obtain near-end and far-end victim waveforms and peak NEXT/FEXT. Cache cross-sections by stackup, widths and separation. At low frequency the quasi-static approximation is useful; dispersive dielectric loss, surface roughness, nearby conductors, finite planes, vias and nonuniform routes are omitted unless modeled. NIST’s microstrip treatment explicitly positions simplified weak-coupling formulas as estimates, not precision guarantees; Simberian describes extracting line parameters with a 2-D field solver. 94.0 98.0

**Accuracy and decision.** Geometry can be exact to the CAD coordinate tolerance; a computed voltage cannot be assigned a universal percentage error from those sources. One published worked comparison gives **15.1 mV versus 15.8 mV**, about **4.4%** relative to the latter, for its particular example—not an error bound across stackups or circuits. Validate a matrix of widths, heights, gaps, coupled lengths, edge rates and terminations against an independent solver and measured coupons before treating voltage as more than a ranking signal. A solver can also be wrong; document its setup and uncertainty. 101.0

**KiCad boundary and implementation cost.** Native DRC can enforce configured clearance; it is not thereby a complete aggregated crosstalk or NEXT/FEXT solver. Start with an audit and spatial index; add incremental local costs only after profiling. Missing stackup, edge rate or termination yields **unknown**, not zero coupling. Guard traces must not be assumed beneficial without checking grounding, as discussed below. 140.0 366.0

## Reference Planes and Return Currents

**Takeaway:** return-path connectivity is a first-class geometry problem, but distance alone does not measure return-current impedance. TI’s guidance warns against routing high-speed traces across plane splits or voids because the return path must detour. 107.0 108.0

**Checkable rule.** Associate each sensitive trace layer and net class with its intended reference plane, including the actual filled copper polygon and net. Project each routed segment onto that polygon; flag uncovered length, crossings of splits, excursions near a plane boundary and crossings of antipad voids. A user-selected reference-edge margin, such as a multiple of H, is an auditable preference—not a universal EMC limit. Perform the check against final zone fills; copper assignment, plane cutouts and board outlines are inputs, not guesses. A deliberate crossing can be waived with a reviewed return-path treatment. Existing KiCad clearance checks do not establish which plane carries return current. 108.0 140.0

**Layer changes.** At every signal via, compare the pre- and post-transition reference nets and layers. If they are the same ground net, look for a ground via connecting both relevant layers within a configurable radius; if the planes have different potentials, a direct via would short supplies and is invalid. Instead flag the need for an appropriate, frequency-effective capacitive or other engineered transition; do not automatically insert one. Altium documents a maximum stitching-via-distance rule and gives **35 mil, approximately 0.9 mm**, as an example. This is an example, not a physics-derived universal limit. 110.0

For a user-supplied rise time, a screening length can be expressed as a fraction of the edge’s propagation distance, `v_p × t_r`, with `v_p ≈ c/√ε_eff`. The allowable fraction must be justified for the particular interconnect and emissions target. The formula is dimensionally useful but does **not** provide a validated return-via distance bound: via inductance, plane resonances and current paths remain unmodeled. Treat it as a warning threshold and calibrate with a 3-D extraction or test coupon. Check that a proposed stitching via really spans the two planes, rather than merely being close in XY.

**Antipads and plane integrity.** Project drill and clearance shapes onto each plane and detect merged antipads, especially continuous rows that cut a return corridor. NXP’s DDR4 example constrains antipad overlap in relation to trace width; use only for that design profile, not as an unconditional rule for every board. Detect geometric overlap exactly, but label its SI impact qualitative. 136.0

**Deployment.** Use hard enforcement only for declared no-crossing regions and real copper clearances; otherwise route with a penalty for unsupported length and audit the final geometry. A narrow ground neck may be electrically inadequate even if polygon connectivity remains intact. Conversely, a flagged void may be harmless for a slow signal. Initial experiment: construct boards with known islands, adjacent same-net planes, different-net planes, split edges and back-to-back antipads, then compare reports to an SI engineer’s review. Runtime scales with segment–polygon candidates; precomputed spatial indexes and cached plane masks keep checks local.

## Topology and Interface Rules

**Takeaway:** define constraints on a graph of named pins and paths, with versioned per-device profiles. Protocol labels are not substitutes for endpoint datasheets, topology, layer velocities or channel budgets.

**Topology model.** Represent each net as a connected graph with pins, junctions and route segments. A daisy chain is an ordered path; a fly-by is an ordered trunk with controlled branches to loads; a T has a named junction and branch requirements; a star has branches from a designated center. Verify pin ordering, allowed branching, maximum electrical stub length and each specified source-to-load path. Do not infer a unique route from a multi-terminal net without resolving cycles and intentional copper shapes. TI’s DDR4 guidance calls for fly-by and short, approximately equal stubs. 230.0

For path delay, calculate `t_path = Σ(length_i/v_i) + Σ(t_transition) + t_package` where the latter terms are known or explicitly estimated. Compare the specified pair of endpoints, not only net total length. For a byte lane, compare data-to-strobe or command-to-clock delays according to the component’s rules; equal physical length across microstrip and stripline is not necessarily equal delay. AMD instructs designers to include package delay unless otherwise specified; TI likewise highlights layer-dependent propagation. Missing package or dielectric information should be reported as an interval or **unknown**. 229.0 287.0

**Examples that are checkable only within the cited vendor profile:**

| Interface and source | Example physical or timing screen | Qualification |
|---|---|---|
| DDR4, AMD UG863, 2026 | **50 Ω** single-ended; maximum **11,000 mil** command/address/control and **5,500 mil** data/strobe in the cited table | Includes stackup, topology and other constraints; not a JEDEC-wide distance. 233.0 |
| DDR5, AMD UG863, 2026 | **40 Ω** single-ended; command/address/control **10,000 mil**; data/strobe **5,000 mil** component or **4,000 mil** DIMM | Other via and layer restrictions apply. AMD notes rate and implementation context matter. 227.0 240.0 |
| LPDDR5, AMD UG583, 2025 | **40 Ω** single-ended; cited command/clock and data lengths **2,000 mil**; data/WCK/RDQS at most **two vias** | Applies to that controller/design guide, not every LPDDR5 device. 237.0 |
| PCIe 4, TI, 2022 | **85 Ω ±5%** differential, **5 mil** intra-pair matching and **15 mil** stub limit in the cited mux guidance | Physical screens do not establish insertion loss, return loss or channel compliance. 246.0 |
| PCIe 5, TI, 2023 | Compute remaining via stub from actual layer transition and backdrill depth; TI illustrates a roughly **51 mil** quarter-wave-based limit for its assumptions | A different criterion or dielectric gives a different limit; use full channel SI. 242.0 |
| PCIe 6 | Measure the same physical attributes and import the actual channel budget | No generally applicable, verified board-only numeric limit established here. |
| USB 3.2 | Apply the applicable TI table’s differential impedance, skew and stub screens; its training material gives **72–120 Ω** as a USB 3.2 range | Check the exact device and document context, not a universal target for every segment. 268.0 |
| USB4 | Inspect impedance, skew, transitions, stubs and insertion-loss budget from the actual system specification | No verified universal layout-length number established here. |
| HDMI 2.1 | Import the cited TI device-family impedance and skew table and use the relevant mode/channel budget | TI labels its tabulation guidance rather than exact values; distinguish FRL from legacy TMDS. 257.0 259.0 |
| MIPI D-PHY, AMD UG863, 2026 | **100 Ω ±10%** differential, **±2 ps** intra-pair skew, and source-specific spacing | Other device guides differ; do not silently substitute a different implementation. 122.0 123.0 |
| MIPI C-PHY | Check all three conductors of each trio, their relative delays and geometry | A published 2.5 Gsps/trio example varies allowed rigid length with flex loss; it is not a general standard limit. 320.0 |
| 1G Ethernet MDI, TI | **100 Ω ±10%** differential and **20 mil** intra-pair matching in the cited checklist | PHY, magnetics and connector placement matter. 275.0 |
| 2.5G/10G Ethernet MDI | Apply the specific PHY/magnetics channel, pair and connector rules | No separately validated rate-specific universal numeric limits established here. |
| RGMII | At the receiver, clock is delayed by **2 ns**; with internal delay enabled, Microchip’s example matches the associated signals within **1 inch** | Do not add a second 2 ns delay accidentally; check transmit and receive paths and actual settings. 278.0 |
| SD | Microchip example: **50 Ω** and signals within **20 mil** | Device-specific card interface guidance. 291.0 |
| eMMC | TI example uses **50 Ω** and stresses propagation differences across layers | Select HS mode, device and pin-pair budget; no universal length-match number is asserted. 287.0 |
| QSPI, AMD UG583, 2025 | **±50 ps** PCB-plus-package skew and **<500 ps** trace delay in the cited profile | Compare actual named signals and include package; SI analysis remains appropriate. 299.0 |

**Via stubs.** For an open stub of length `l`, a first resonance estimate is `f ≈ v_p/(4l)`; it is a screening approximation, not the full discontinuity response. A through-via used between two inner layers can leave an unused barrel at one or both ends. Model actual drill span, board thickness, layer elevations, backdrill direction, manufacturing tolerance and residual stub. TI’s 2026 USB hub guide recommends **less than 15 mil** in its setting; AMD recommends or requires blind/backdrilled vias in particular DDR5/LPDDR5 cases. 243.0 232.0 Hard-fail only when the selected design profile and fabrication process specify a limit; otherwise warn and hand off to channel analysis.

**Accuracy and KiCad.** Graph connectivity and declared lengths are directly checkable; dielectric variation, connector and package discontinuities, fiber weave and frequency-dependent loss require a broader model. KiCad’s configured length/skew and clearance DRC is useful but is not evidence of endpoint-specific protocol compliance. Test path extraction on T-junctions, tees close to pads, star points and backdrilled multilayer examples; compare the extracted pin-pair delays to a reference script and actual layer stackup. 147.0 317.0

## Power Integrity and EMC

**Takeaway:** layout-only checks can identify poor current-loop geometry and risky structures; they cannot establish the power rail’s complete frequency-domain impedance or radiated-emissions compliance.

**Power-delivery checks.** Identify each capacitor’s supply and return pads, connected vias, local planes and load pads. Measure route length, width, via count and loop geometry; warn about unnecessarily long or asymmetric paths and disconnected islands. TI discusses extracting DC resistance and capacitor loop inductance and using closely coupled power/ground plane pairs. A basic copper estimate is `R = ρl/A`, using actual copper thickness and a stated temperature; a barrel estimate can use its conducting annulus and plating thickness. Such calculations omit constrictions, plating variation, sharing and thermal coupling unless modeled. 200.0 201.0

For a plane pair, a first estimate is `C ≈ εA/d` for effective overlapping area A and dielectric thickness d. Given a lumped L and C, `f₀ ≈ 1/(2π√LC)`; ADI’s example of **0.1 µF and 1 nH** yields about **16 MHz**. Neither calculation is a complete plane-mode or antiresonance analysis. Target impedance is `Z_target = ΔV_allowed/ΔI_step`, only when the relevant allowable transient and current step are supplied. Compute target and warn if user-imported network data exceed it; do not claim that plane shape alone determines the target or actual `Z(f)`. Capacitor bias derating, ESR/ESL, placement, VRM output, package and load currents are essential. 207.0 197.0

**Via current.** Check specified current against a user-approved via stack and thermal model, including number of vias, actual barrel plating, current sharing and acceptable temperature rise. A geometric minimum via count is a useful configurable rule; it is not a universal ampacity certificate. IPC-style empirical trace formulas should not silently be applied to vias, especially when plane heat spreading is unknown. Compare candidate estimates with the fabricator’s plating assumptions and thermal analysis before imposing a hard limit.

**EMC and edge rules.** Use configurable distance from sensitive routes or power-plane edges to the board edge, and audit the reference-plane boundary. An Infineon application note proposes a **20H** power-plane edge setback and a ground ring with stitching vias no more than **5 mm** apart in its context; the H definition and frequency range must travel with that profile. TI describes wavelength-based fence spacing, including a **λ/20** rule of thumb in a particular guard/fence context. Compute wavelength in the relevant medium at a user-supplied frequency; neither number is a universal emissions guarantee. 369.0 362.0

A guard can consume scarce area, alter impedance, resonate or worsen coupling if poorly grounded. TI warns that ground pour without adequate vias can increase coupling; an Altium example cautions that some apparent improvement is attributable to increased separation. Prefer solid reference continuity and separation first; audit guard connectivity and fence gaps rather than automatically placing copper. 366.0 371.0

**Cost and validation.** Hard rules are appropriate for declared board-edge keepouts and connectivity. Loop length, capacitor proximity and fences are costs or audits. Shortest XY distance alone can be misleading if the return is forced around a cutout. Compare predicted resistance and loop ranking against four-terminal resistance and impedance measurements on small coupons, then test larger multilayer boards; report component tolerances and the frequency range. Native geometry DRC helps but does not measure PDN or emissions. 140.0 201.0

## Safety and Manufacturing

**Takeaway:** safety and fabrication checks are high-value when the governing standard, service and assumptions are explicit. They are dangerous when a convenient table is silently applied to an unspecified product.

**Clearance versus creepage.** Clearance is the shortest relevant through-air distance; creepage is a path along an insulating surface, subject to the applicable standard’s treatment of slots, grooves, coatings and barriers. Select rules using working and transient voltage, insulation type, pollution degree, material group/CTI, altitude, frequency, product category and applicable edition. IEC 60664-1:2020 with **Amendment 1:2025** is an insulation-coordination framework; the end-product standard may add or override requirements. TI’s 2024 seminar distinguishes the IEC 60664-1, IEC 62368-1, IPC-2221B, IPC-9592B and UL 796 contexts. They are not interchangeable tables. 159.0 173.0

For illustration only, TI’s excerpt of IEC 60664-1 Table F.4 gives, at **400 V RMS**, pollution degree 2, **2 mm basic / 4 mm reinforced** creepage for material group I, versus **4 mm / 8 mm** for group III in the cited subset. CTI boundaries distinguish groups; verify material data and the complete applicable standard. This example does not establish clearance, slot treatment or compliance for an actual product. 152.0 155.0

**Router rule.** Attach a reviewed minimum clearance and creepage to named net classes or insulation barriers. Enforce copper separation as **hard** only after values are approved. Use an exact surface-path audit that respects actual board edges, holes and slots and the chosen standard’s minimum slot-width treatment; do not simply subtract a slot’s width or assume every narrow slot adds path length. Flag unmodeled component surfaces, conformal coating, contamination, vertical surfaces and certification exceptions. IEC/UL/IPC signoff remains with the responsible engineer and certification body.

**KiCad 9/10:** both document configured creepage checking between copper objects on different nets; physical clearance also needs appropriate rules. KiCad 9 release material identifies new creepage, differential-skew and acute-angle checks. These are checks of configured geometry, not automatic insulation classification or a guarantee that every product-standard surface path is represented. Validate slot geometry and the exact released version with regression cases; do not assume a development regression test describes all deployed versions. 144.0 140.0 147.0 151.0

**Manufacturing checks.**

| Feature | Check and action | Important limit |
|---|---|---|
| Acid traps / acute corners | Detect acute re-entrant copper wedges and narrow etchant-access geometries; warn or prohibit according to fabricator rule. | A geometric acute-angle check is not a measured etch failure; modern process capability varies. 183.0 190.0 |
| Copper balance / thieving | Compute per-layer and local-window copper density and top/bottom imbalance; report extremes against a supplied process window. Treat proposed fill as an engineer-reviewed suggestion. | Board outline, panelization, plated areas, layer stack and fabricator process matter; no universal density percentage was established. |
| Solder-mask sliver | Calculate mask web between expanded openings, including shape and manufacturing tolerance; hard-fail only against the selected process minimum. | KiCad mask geometry and fab CAM expansion/merging can differ. OSH Park’s two-layer page lists **4 mil** mask web. 216.0 |
| Annular ring | For concentric circles, nominal ring is `(pad diameter − finished hole diameter)/2`; check smallest geometric ring for offsets and noncircular pads. | Finished-hole versus drill-file semantics, registration and breakout allowances matter. Do not equate nominal CAD ring to as-built minimum. 190.0 |
| Tombstoning | Compare thermal connections and copper mass around both pads of small two-terminal parts; warn about markedly unequal spokes or necks. | An assembly-risk heuristic, not proof of a defect; paste, footprint, component and reflow profile matter. Eurocircuits discusses matched connections and a **0.25 mm** initial track section in its example. 188.0 194.0 |

Professional DRC supports online/batch minimum annular-ring, acute-angle and solder-mask bridge rules. Some are already available in KiCad as configured DRC or custom constraints: use those outputs and add missing fabricator-specific process semantics, not a competing generic pass label. 190.0 140.0

**Fabricator profiles, not one global “PCB minimum.”** Examples below describe only the listed service or published capability, as accessed for this report; obtain confirmation at order time. Store source URL, retrieval date, service, layer count, copper weight, finish, drill semantics, standard versus extreme status and unit conversion. Values are not all directly comparable.

| Fabricator | Published example and profile implication |
|---|---|
| JLCPCB | Its capability page distinguishes standard and extreme dimensions and copper-dependent limits; encode the selected process rather than use the smallest advertised feature. 212.0 |
| PCBWay | Published standard minimum trace and spacing **0.1 mm / 4 mil**; advanced processes and layer/drill options differ. 218.0 |
| OSH Park | Two-layer service: **6 mil** trace/space, **5 mil** annular ring and **4 mil** mask web; other services differ. 216.0 213.0 |
| Eurocircuits | Pattern classes specify track and isolation separately by inner/outer layer; the manufacturing classification must be selected. 215.0 |
| AISLER | Vendor-published rules vary by layer count, copper weight and finish, including separate 2025 six-layer-plus information. Do not apply a 2-layer HASL value to a 6-layer ENIG board. 307.0 308.0 |

**IPC class caveat.** IPC class 1/2/3 acceptance criteria, product specification, fabrication allowance and the CAD pad size are distinct. The available primary excerpts do not establish a complete authoritative per-class annular-ring/breakout table, nor the latest applicable UL 796 spacing table. Import engineer-licensed, edition-specific tables when available; do not invent hard-coded values or assume IPC class alone determines a fabricator’s ring. A machine-readable profile is an implementation proposal, not a claim that all five manufacturers publish a stable official API. Test each profile with passing/failing coupon geometry and manufacturer CAM feedback.

## Synthesis

The strongest near-term additions are **deterministic checks on declared intent**, followed by calibrated estimates and external signoff. Compare options on three axes: (1) **evidence and correctness**—polygon geometry is more directly checkable than induced voltage or full-network impedance; (2) **data requirements**—safety and high-speed analysis need product, stackup and endpoint metadata; (3) **runtime and adoption**—post-route audits are easier to validate before integrating a rule into the search cost. Never interpret missing data as a pass. Version every profile and preserve the source, edition, units, assumptions, waiver and tool version in the report.

**Ranked recommendations.** Costs are relative engineering effort, not measured runtime. Board-size labels describe expected usefulness, not a promise of speedup. Benefits remain hypotheses until evaluated on representative small, medium and large boards.

| Rank / cost | What to implement and evidence | Needs; benefit and board size | Principal risk; cheapest experiment |
|---|---|---|---|
| 1 — Small | **Typed, versioned constraint profiles and unknown-state reporting.** Separate hard, cost and audit; professional tools separate DRC and analysis. 81.0 | Named nets/pins, units, scope and source; all sizes; enables safe adoption of every later check. | False authority from defaults; load one complete and one deliberately incomplete profile and test deterministic output. |
| 2 — Medium | **Reference-plane coverage and transition audit.** 108.0 110.0 | Filled polygons, stackup, designated references; especially medium/large multilayer boards; highlights likely return discontinuities. | Wrong reference net and stale fills; five small split/void/via fixtures reviewed by an SI engineer. |
| 3 — Medium | **Pin-pair topology and delay constraints.** 230.0 229.0 | Pin identities, per-layer velocities, package delays, branch intent; medium memory buses and large systems benefit most. | Ambiguous multi-terminal graphs; compare fly-by, T and star fixtures against hand-calculated paths. |
| 4 — Small | **Via span, residual stub and backdrill audit.** 243.0 232.0 | Layer elevations, drill span, fabrication tolerance and profile-specific limit; medium/large fast boards. | Incorrect drill semantics or false hard limits; calculate three known via stacks and compare to fab drawing. |
| 5 — Medium | **Fabricator/service capability profiles and mask/ring audits.** 216.0 215.0 | Service, copper, finish, layers, drill convention; all board sizes, especially low-cost prototypes. | Stale or incomparable limits; submit one passing and one failing coupon to the chosen fab’s CAM review. |
| 6 — Medium | **Insulation-aware clearance/creepage workflow using KiCad where applicable.** 159.0 144.0 | Approved standard/edition, voltages, CTI, pollution, slots and product scope; any safety-relevant board. | Misapplied standard creates safety hazard; test one reviewed low-voltage and one high-voltage slot fixture against expert calculation. |
| 7 — Medium | **Parallel-exposure geometry and aggressor budgets.** 80.0 | Gap definition, layer, victim/aggressor classes; dense medium/large boards. | Geometry is not noise voltage; compare ranked exposures against a small coupled-line simulation set. |
| 8 — Large | **Calibrated coupled-line NEXT/FEXT screening.** 94.0 98.0 | Cross-section, dielectric, terminations, rise time, numerical reference; dense high-speed boards. | Unbounded model error or omitted vias; compare a few cross-sections and measured coupons before enabling any threshold. |
| 9 — Medium | **PDN geometry and loop audit.** 201.0 | Supply/return mapping, capacitor pads, plane layers; medium/large power-dense boards. | Confusing geometry ranking with target-impedance compliance; measure two alternative capacitor/via layouts. |
| 10 — Small | **Acute corners, density and thermal-imbalance audits.** 190.0 188.0 | Fab and assembly rules, copper fills, footprint classes; all sizes, particularly dense SMT. | Excessive false positives and panelization blindness; run a small board through supplier DFM and compare findings. |
| 11 — Small | **Optional edge and fence audits, not automatic guard insertion.** 369.0 366.0 | Frequency, reference, chosen EMC profile; medium/large boards with sensitive edges. | Guard and via fences can degrade performance or use routing area; compare two coupon layouts with near-field or emissions scans. |

**Searched for but not established:**

- A primary, universally applicable closed-form error bound for arbitrary PCB crosstalk, return-path impedance or via current across real stackups; the cited models support conditional estimates and local calibration, not such a guarantee.
- A universally valid rise-time-to-stitching-via distance, 3W/5W rule, copper-balance percentage or fence pitch. Examples above are scoped rules, not universal laws.
- Complete, current, freely inspectable primary tables for **IEC 62368-1, IPC-2221B and UL 796**, including every voltage, pollution degree, material group, slot and altitude condition; nor a verified full IPC class 1/2/3 annular-ring acceptance table. Obtain the licensed standards and product-specific interpretation before encoding safety or acceptance defaults.
- A verified board-only numeric profile applicable to every **PCIe 6, USB4, 2.5G or 10G Ethernet** design; complete authoritative HDMI 2.1 and C-PHY channel requirements; and full machine-readable authoritative rule APIs for all five fabricators. These are explicit gaps, not assertions that the specifications or manufacturer data do not exist.
- A measurement-backed estimate of routing runtime, completion improvement, SI yield or defect reduction for this particular router and its board corpus. The ranking is a test plan, not a benchmark result.

## References

1. *IPCB_ParallelSegmentConstraint interface | Altium Designer SDK*. https://docs.developer.altium.com/ad-sdk-docs/reference/pcb/IPCB_ParallelSegmentConstraint
2. *5.1.2. Cross Talk Minimization - 2025-12-16*. https://docs.altera.com/r/docs/683073/current/an-958-board-design-guidelines/cross-talk-minimization
3. *High Speed Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/high-speed
4. *Constraint Manager User Guide - 05 - Constraint Analysis*. https://resources.pcb.cadence.com/constraint-manager-user-guide/05-constraint-analysis
5. *HyperLynx*. https://static.sw.cdn.siemens.com/siemens-disw-assets/public/82434/en-US/Siemens-SW-DDRx-Design-and-Verification-FS-82434-C1.pdf
6. *Your #1 defense against a crosstalk crisis - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2025/07/10/crosstalk
7. *Crosstalk between microstrip transmission lines*. https://nvlpubs.nist.gov/nistpubs/Legacy/IR/nistir5015.pdf
8. *How Interconnects Work: Crosstalk Quantification*. http://www.simberian.com/AppNotes/HIW-Crosstalk-Quantification-2024-02-14.pdf
9. *COUPLED TRANSMISSION LINES AND CROSSTALK | Bert Simonovich's Design Notes*. https://blog.lamsimenterprises.com/2022/08/14/coupled-transmission-lines-and-crosstalk
10. *High-Speed Interface Layout Guidelines (Rev. J)*. https://www.ti.com/lit/pdf/spraar7
11. *High-Speed Layout Guidelines for Signal Conditioners and USB Hubs (Rev. A)*. https://www.ti.com/lit/pdf/slla414
12. *High Speed Design | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/high-speed-design
13. *MIPI D-PHY - MIPI D-PHY - UG863*. https://docs.amd.com/r/en-US/ug863-versal-pcb-design/MIPI-D-PHY
14. *MIPI_CSI D-PHY routing constraints (up to 2.5 Gbps) - QRB5165 Hardware Design Guide*. https://docs.qualcomm.com/bundle/publicresource/topics/80-PV086-5P/mipi-csi-d-phy-routing-constraints-up-to-2dot5-Gbps.html
15. *AN5097, Hardware and Layout Design Considerations for DDR4 SDRAM Memory Interfaces - Application Note*. https://community.nxp.com/pwmxy87654/attachments/pwmxy87654/imx-processors/188384/1/AN5097.pdf
16. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
17. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
18. *Introduction*. https://docs.kicad.org/9.0/en/introduction/introduction.pdf
19. *Detailed Description*. https://docs.kicad.org/doxygen/test__drc__creepage__issue24597_8cpp.html
20. *Demystifying Clearance and Creepage Distance for High-Voltage End Equipment*. https://www.ti.com/lit/ml/slup419/slup419.pdf?ts=1796825897546
21. *Demystifying clearance and creepage distance for high-voltage end equipment presentation*. https://www.ti.com/lit/pdf/SLUP421
22. *IEC 60664-1:2020+AMD1:2025 CSV | IEC*. https://webstore.iec.ch/en/publication/107319
23. *8 Common DFM Problems PCB Design Rules Catch Before Fab | Altium*. https://resources.altium.com/p/common-dfm-problems
24. *Tombstoning - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-assembly-guidelines/tombstoning
25. *Manufacturing Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/manufacturing
26. *Tombstoning And Solder Defects Layout Fixes That Improve First Pass Yield*. https://www.eurocircuits.com/article/tombstoning-and-solder-defects-layout-fixes-that-improve-first-pass-yield/
27. *Ultra-Low PDN Impedance Measurements Using 2-Port VNAs*. https://www.keysight.com/content/dam/keysight/en/doc/gate/application-notes/5989-5935.pdf
28. *Sitara Processor Power Distribution Networks: Implementation and Analysis (Rev. H)*. https://www.ti.com/lit/an/sprac76g/sprac76g.pdf
29. *Power Delivery Network Analysis (Rev. A)*. https://www.ti.com/lit/an/swpa222a/swpa222a.pdf
30. *MT-101: Decoupling Techniques*. https://www.analog.com/media/en/training-seminars/tutorials/MT-101.pdf
31. *PCB Manufacturing & Assembly Capabilities - JLCPCB*. https://jlcpcb.com/capabilities/Capabilities
32. *OSH Park Docs ~ KiCad ~ Design Rule Setup*. http://docs.oshpark.com/design-tools/kicad/kicad-design-rules
33. *Classification - Eurocircuits*. https://www.eurocircuits.com/technical-guidelines/pcb-design-guidelines/classification
34. *OSH Park Docs ~ Services ~ 2 Layer Prototype Service*. https://docs.oshpark.com/services/two-layer
35. *PCB Capabilities - Custom PCB Prototype the Easy Way - PCBWay*. https://www.pcbway.com/capabilities.html
36. *Physical Design Rules for DDR5 Signals - Physical Design Rules for DDR5 Signals - UG863*. https://docs.amd.com/r/en-US/ug863-versal-pcb-design/Physical-Design-Rules-for-DDR5-Signals
37. *Required Memory Routing Guidelines for All Interfaces - Required Memory Routing Guidelines for All Interfaces - UG583*. https://docs.amd.com/r/en-US/ug583-ultrascale-pcb-design/Required-Memory-Routing-Guidelines-for-All-Interfaces
38. *AM62x DDR Board Design and Layout Guidelines (Rev. C)*. https://www.ti.com/lit/pdf/SPRAD06
39. *Required Memory Routing Guidelines for All Interfaces - Required Memory Routing Guidelines for All Interfaces - UG863*. https://docs.amd.com/r/en-US/ug863-versal-pcb-design/Required-Memory-Routing-Guidelines-for-All-Interfaces?section=udq1537036121145__fig_tvg_dj3_gfb
40. *Physical Design Rules for DDR4 Signals - Physical Design Rules for DDR4 Signals - UG863*. https://docs.amd.com/r/en-US/ug863-versal-pcb-design/Physical-Design-Rules-for-DDR4-Signals
41. *Physical Design Rules for LPDDR5 Signals - Physical Design Rules for LPDDR5 Signals - UG583*. https://docs.amd.com/r/en-US/ug583-ultrascale-pcb-design/Physical-Design-Rules-for-LPDDR5-Signals
42. *PCB Routing Guidelines for DDR5 Interfaces - PCB Routing Guidelines for DDR5 Interfaces - UG863*. https://docs.amd.com/r/en-US/ug863-versal-pcb-design/PCB-Routing-Guidelines-for-DDR5-Interfaces
43. *ti.com*. https://www.ti.com/lit/an/snla426/snla426.pdf?ts=1759212888687
44. *High-Speed Layout Guidelines for Signal Conditioners and USB Hubs (Rev. A)*. https://www.ti.com/lit/an/slla414a/slla414a.pdf?ref_url=https%253A%252F%252Fwww.google.com%252F&ts=1794414115469
45. *Layout Guidelines of PCIe® Gen 4.0 Application With the TMUXHS4412 Multiplexer*. https://www.ti.com/lit/an/slaae45/slaae45.pdf?ref_url=https%253A%252F%252Fti.com%252Flit%252Fpdf%252FSLAAE45&ts=1792981637511
46. *High-Speed Layout Guidelines for Signal Conditioners and USB Hubs (Rev. A)*. https://www.ti.com/lit/an/slla414a/slla414a.pdf?ts=1792418212794
47. *High-Speed Layout Guidelines for Signal Conditioners and USB Hubs*. https://www.ti.com/lit/an/slla414/slla414.pdf?ts=1754986815574
48. *Presentation Title Here*. https://www.ti.com/content/dam/videos/external-videos/de-de/4/3816841626001/6087491555001.mp4/subassets/usb_layout_basics.pdf
49. *Ethernet PHY PCB Design Layout Checklist*. https://www.ti.com/lit/an/snla387/snla387.pdf
50. *PCB Design and Layout Guide*. https://ww1.microchip.com/downloads/en/appnotes/vppd-01173.pdf
51. *AM62Px eMMC Board Design and Layout Guidelines*. https://www.ti.com/lit/an/spradp5/spradp5.pdf
52. *11.2.2 Design Layout Recommendations*. https://onlinedocs.microchip.com/oxy/GUID-D6349AB0-E94B-4B05-AF38-27CC9603908D-en-US-3/GUID-6705C211-F5B7-4FA8-B3EC-7A6255BDD3C5.html
53. *QSPI - QSPI - UG583*. https://docs.amd.com/r/en-US/ug583-ultrascale-pcb-design/QSPI
54. *PCB Design Rules - 🔎 Design Rules - AISLER Creative Community*. https://community.aisler.net/t/pcb-design-rules/41
55. *6L+ Layer 35µm ENIG Design Rules - 🔎 Design Rules - AISLER Creative Community*. https://community.aisler.net/t/6l-layer-35-m-enig-design-rules/5467
56. *System-Level C-PHY High-Speed Signal Integrity Analysis for Mixed and Virtual Reality Systems*. https://www5.cadence.com/rs/070-BII-206/images/DesignCon_2025_System-Level_C-PHY_SI_Analysis_for_Mixed_and_Virtual_Reality_Systems.pdf?version=0
57. *Mitigation Techniques for EMI Sources for EMC Compliance*. https://www.ti.com/lit/wp/stda033/stda033.pdf?ts=1796239121547
58. *Microsoft PowerPoint - 5-Crosstalk on PCB Layouts.pptx*. https://www.ti.com/content/dam/videos/external-videos/en-us/9/3816841626001/6307563213112.mp4/subassets/crosstalk-on-pcb-layouts-presentation-quiz.pdf
59. *AP24026 - EMC and System-ESD Design Guidelines for Board Layout*. https://www.infineon.com/assets/row/public/documents/30/42/infineon-ap2402635-general-pcb-applicationnotes-en.pdf
60. *Crosstalk or Coupling in High Speed PCB Design | Altium.com*. https://resources.altium.com/p/crosstalk-or-coupling
