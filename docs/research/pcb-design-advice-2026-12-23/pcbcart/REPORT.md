# Evidence-Based PCB Placement, Routing and Release Checks

## Executive Summary

- **Use assembler profiles, not one universal gap**: JLCPCB recommends **0.15 mm** between 0201/0402 chips; Bittele specifies **40 mil (1.016 mm)** between passives. Both are primary statements of their own processes, not interchangeable IPC limits. [2][1]
- **Courtyard non-overlap is insufficient**: KiCad library excess is normally **0.25 mm per part**, but Bittele requires **2.54 mm** between QFN/QFP packages and **6.35 mm** between those packages and BGAs. Add process-access checks separately. [3][1]
- **Wave direction is a process input**: Power Integrations requires InSOP-24 leads perpendicular to travel; Bittele specifies **45°** for a QFP only if wave soldering is unavoidable. These are not reflow orientation rules. [6][1]
- **MLCC stress needs a warning, not a universal exclusion**: Murata gives **10 mm or more** from edges, screw holes and connectors as an example, and recommends parallel alignment with separation lines. Board construction changes the strain relationship. [4][4]
- **Do not split ground automatically**: ADI explicitly warns that a split usually increases return inductance; partitioning by placement is normally preferable. A shortest-distance router must respect return paths. [8][8]
- **Silkscreen is a good immediate numeric check**: JLCPCB standard printing specifies **1.0 mm height, 0.15 mm stroke and 0.15 mm clearance to mask openings**; fine printing is a different process. [7][7][7]
- **Release checking must extend beyond board geometry**: Bittele identifies BOM/centroid disagreement, missing parts and stale coordinates as real incoming-file problems. Generating a file does not validate its meaning. [1]

**Evidence classes used below:** **(a)** directly confirmed in a primary source, including a supplier's own process requirements; **(b)** an author-only recommendation or uncorroborated heuristic, not a validated general limit; **(c)** not verified in the available evidence. A primary supplier recommendation can be class (a) as a statement of that supplier's practice without being experimentally validated or universal.

**Conditions convention:** Unless a row says otherwise, the cited source does **not specify part height, board thickness, copper weight or solder alloy/profile** for that number. Those missing conditions are not permission to assume 1.6 mm FR-4, 1 oz copper or lead-free reflow. Dates below are publication/update dates where available; an absent revision/date is identified rather than inferred from a URL.

## Part spacing, courtyards and assembly access

**Implement package-pair spacing as a selected assembler profile, measured from an explicitly defined boundary.** Bittele defines its gaps from the pad edge or body edge, whichever gives the smaller distance. JLCPCB's extracted table includes a measurement illustration whose geometry was not recoverable as text; confirm its boundary before implementing a hard check. [1][2]

Primary sources: Bittele, Rigid PCB Design for Assembly Guide, ©2025, guide update reported as February 24, 2025, no numbered revision verified; JLCPCB, Minimum Spacing Requirements for SMD Components, updated September 9, 2026, no numbered revision. All values in the next table are **class (a), supplier-specific**. Bittele's mil values have been converted using 0.0254 mm/mil. [1][2]

| Package pair | JLCPCB recommended minimum, mm | Bittele minimum, mm |
|---|---:|---:|
| 0201–0201, 0201–0402, 0402–0402 | 0.15 | Passive–passive: 1.016 |
| 0201/0402–0603/0805; 0603/0805 mutually | 0.18 | Passive–passive: 1.016 |
| 0201 through 0805–1206 | 0.25 | Passive–passive: 1.016 |
| 1206–1206 | 0.35 | Passive–passive: 1.016 |
| Chip–SOIC; chip–QFP; chip–QFN | 0.4; 0.5; 1.0 | 1.016; 2.54; 2.54 |
| SOIC–SOIC; QFN–QFN; QFP–QFP | 0.5; 1.0; 1.25 | 1.27; 2.54; 2.54 |
| QFN–QFP; QFN–SOIC; QFP–SOIC | 1.0; 1.0; 1.25 | 2.54 each |
| BGA–chip/SOIC/SOT | 1.0 | 3.175 |
| BGA–QFN/QFP | 1.5 | 6.35 |
| BGA–BGA | 2.0 | 6.35 |
| Passive–DIP; SOIC–DIP | Not in SMD table | 1.524 each |

These are selected requested pairings, not an assertion that the two suppliers classify every package identically. The source matrices explicitly disagree by several-fold; that contradicts any claim of one industry-wide minimum. [2][2][1][1]

**Courtyard comparison.** KiCad Library Convention F5.3, live page, revision/date not displayed, specifies excess **0.25 mm**, reduced to **0.15 mm** for parts smaller than 1.5 mm in any dimension; connector/canned-capacitor/crystal excess **0.5 mm**, BGA/WLCSP **1.0 mm**. These are class (a) library conventions, not assembler acceptance limits. For two nominal boundaries, two 0.25 mm courtyards just touching imply approximately 0.5 mm separation, not 0.25 mm. Body tolerances and pad protrusion still matter. [3][3][3]

I could **not directly verify the IPC-7351 A/B/C courtyard-excess tables**, their package exceptions, or their revision-specific values from an official full standard. Secondary transcriptions are insufficient to label the often-repeated 0.5/0.25/0.1 mm figures as verified IPC requirements. Do not confuse density levels with Bittele's separately described zero-rotation conventions. IPC-7352 and IPC-SM-782 likewise remain unverified here.

**Non-overlap still fails** for rework/nozzle access, opposing BGAs, edge tooling and tall-part inspection. Bittele discourages BGAs at matching X–Y positions on opposite sides because of X-ray and rework difficulty. Its automated-assembly edge requirements are **3.18 mm top, 7.62 mm secondary side**; the latter is for paste-printing hold-downs, not electrical clearance. [1][1][1]

A general SMD-to-bare-through-hole-pin, SMD-to-connector or tall-to-short clearance was **not verified**. The DIP figures above do not establish one. Selective soldering requires the actual nozzle/tool envelope; a single courtyard cannot represent it. I also could not verify a universal primary-source **45° optical inspection angle** or a corresponding height-to-gap formula. Treat such formulas as class (b), machine-dependent suggestions until the assembler supplies camera and rework geometry.

## Orientation and solder process

**Wave soldering needs directional constraints; reflow needs a different model.** Power Integrations AN-79, **Rev. C, March 2023**, confirms solder thieves for InSOP-24 and HSOP-28 and requires InSOP-24 leads perpendicular to board travel. Thief location, size and shape may need modification for the wave equipment. This is class (a), package-specific guidance—not a universal SOIC footprint transform. [6][6][6][6]

Bittele's 2025 guide identifies the mechanism of tall-part shadowing: a body blocks the wave from reaching another part's pad. Its **45° QFP rotation** is an exception to its recommendation against wave soldering QFPs; exposed-pad QFPs, QFNs, BGAs and other leadless packages are unsuitable for that process in its guide. Solder thieves belong at the last functional pads to leave the wave. These rules contradict indiscriminate “align every package the same way” placement. [1][1][1]

For chip parts and connectors, drawings and package-specific process instructions are essential: saying simply “parallel” is ambiguous unless it names the body axis, pin rows or leads. I did not establish a complete primary-source numeric orientation rule covering all chip sizes, standard SOICs and connector types. Do not generalize the InSOP lead-direction requirement to every connector.

**There is measured reflow orientation evidence, but not a universal tombstone multiplier.** A Study of 0201's and Tombstoning in Lead-Free Systems, Phase II, conference paper reported as 2008, no revision verified, reports approximately **17,400 ppm versus 6,563 ppm** for parallel versus perpendicular orientations in the investigated configuration. Importantly, its Phase II response combines soldering defects rather than tombstones alone. The experiment used 0201 resistors/capacitors, lead-free solder systems, a ramp profile and air; it cannot establish the same effect for 0402/0603 or another oven. [9][9][9]

**Common polarization direction is a soft preference.** Bittele recommends consistent orientation and says it improves automatic-assembly efficiency, but supplies no measured placement-time saving or fault-rate reduction. Thus the recommendation is primary class (a); a claimed quantitative benefit is class (c). Allow routing, thermal and stress requirements to override it. [1]

On a **reflow-only board**, disable wave solder thieves, wave-entry/exit constraints and wave-fluid shadowing checks. Keep polarity clarity, thermal-balance checks and machine-specific inspection access. Reflow can still exhibit temperature shadowing, but that is not the same phenomenon as blocking molten solder.

## Second-side reflow and mechanical stress

**Bottom-side retention should be a process-qualified warning, not a universal mass rejection.** The often-quoted **30 g/in² of solderable pad area**, approximately **0.0465 g/mm²**, is an empirical tin-lead screening rule. It is not a verified general lead-free limit. Component Candidacy of Second Side Reflow with Lead-Free Solder, *Materials Transactions* 47(6), 1577, published **June 15, 2006**, examines this problem experimentally. Its discussion treats the established mass/area approach conservatively; it does not justify copying a universal threshold across packages and profiles. [15][15]

ITW EAE's upside-down-reflow load note, revision/date not verified, instead discusses retention in terms of joint circumference and gives a practical **4 mg/mm of joint circumference** estimate with a safety factor. Its comparison to the area heuristic is conditional on very small joint areas. These two normalizations are not interchangeable. Class (b) is appropriate for adopting either as a general design threshold; actual process qualification can promote a supplier-approved threshold to a hard check. [10]

**Murata provides the strongest directly verified layout number, but calls it an example.** Its strain-crack article, published August 28, 2012, no numbered revision, suggests **10 mm or more** from board edges, screw holes and connectors. It reports customers commonly choosing **500 µstrain** for life-impacting applications or **1,000 µstrain** for consumer products, while explicitly saying board type and thickness change component stress. These are customer process-control practices, not universal capacitor survival limits. [4][4][4]

| Vendor | Supported conclusion | Numeric distance / measured distance curve |
|---|---|---|
| Murata | Parallel to separation line; avoid corners and stress concentrations; slots can help | Example ≥10 mm; no universal fault-rate-versus-distance curve verified |
| TDK | Land/wiring geometry and flex-resistant terminations matter | No general edge/tab/screw/connector distance verified |
| KEMET | Connectors and depanelization are high-risk locations | No general numeric keepout or distance curve verified |
| Samsung | Mounting orientation and cutting/screw stresses need attention | No general numeric distance verified |
| KYOCERA AVX | Flex termination performance is distinct from layout clearance | Bend-test displacement must not be used as an edge keepout |

The TDK, KEMET, Samsung and AVX conclusions are qualitative in the available primary material; the requested complete numeric vendor comparison remains class (c). In particular, **2 mm or 5 mm bend-test deflection is not 2 mm or 5 mm distance from a board edge**. [16][17][18][19]

Murata's layout article, published June 27, 2013, no numbered revision, recommends the long dimension parallel to a break line and provides bending-survival illustrations. Its slot comparison uses **1.6 mm FR-4** FEM models, not a measured universal clearance curve. I could not recover numerical survival data sufficient to specify fault rate against orientation and distance. V-score lines, breakaway tabs and routed slots therefore need separate stress-risk annotations; a slot is not automatically harmless because it can also concentrate stress at its end. [5][5][5][5]

## Power, grounding and routing

**Replace “use a power layer” and “shortest path” with impedance, return-path and topology constraints.** A wide trace or local pour can satisfy a particular DC-drop/current requirement, but that does not establish equivalence to a plane for AC return inductance, shielding or distributed capacitance. No universal width or pour-area threshold giving that equivalence was verified. IPC-2152 current/temperature-rise sizing and an actual stackup are needed for current capacity; a fixed copper-width rule cannot silently substitute for them.

ADI AN-1142, Techniques for High Speed ADC PCB Layout, revision/date not established from the retained page, directly contradicts automatic analog/digital ground splitting. Its normal recommendation is a connected ground plane and circuit partitioning; a split raises return inductance and hence noise through **V = L·di/dt**. It also describes exceptions when mechanical constraints prevent sensible partitioning. This is a conditional engineering recommendation, not proof that every split is wrong. [8][8][8][8]

ADI's AN-136, revision/date not verified here, discusses separate signal/power ground treatment in switching-regulator layouts. That is counterevidence to a blanket “never separate grounds” rule, not a reason to cut a mixed-signal return plane arbitrarily. Circuit-specific current paths and the device datasheet determine the connection. [20]

**No general switcher-to-analog distance was established.** A ROHM PCB layout checklist includes a **10 mm** separation criterion in its particular noise-sensitive-path context; it is not a universal radius around every switching or high-current part. Revision, exact applicability and stackup were not fully verified, so do not ship it as a general hard rule. [21]

“Shortest” also fails when the electrical requirement is topology or matching. TI's DDR4 layout guidance, **Rev. C, March 2022 revised March 2025**, requires fly-by routing and length matching, including extending shorter paths. Kelvin sensing needs dedicated sense connections rather than a convenient shared power path. These are class (a) counterexamples to an unconstrained shortest-path optimizer, but their numeric tolerances must come from the selected interface/device specification, not this generic report. [12][12][22]

For implementation, minimize loop area and estimated impedance as soft objectives, reject inappropriate reference-plane crossings where the design supplies the required return reference, and attach explicit length/skew/topology constraints to exceptional nets. No measured universal “separate all related functional blocks by X mm” rule was verified.

## Solderability and heat

**Thermal symmetry is supportable; universal spoke dimensions and hot-part spacing are not.** The 0201 experimental paper identifies pad thermal balance as a design factor and explains how one end wetting first can lift a component. But it does not establish a numerical ratio of attached copper area or trace width that universally prevents tombstoning. [9]

The measured 0201 orientation result above must not be relabeled as an unequal-copper experiment. Nor can differing padstack results be taken as proof of a specific copper-width ratio: pad size, paste volume, finish and profile are separate variables. Phase II deliberately used adverse conditions and reported **26,814 ppm** overall defects; its authors warn against directly comparing bulk Phase I and II results. [9]

I could not verify measured tombstone-rate curves against unequal pad copper or unequal trace width for **all three of 0201, 0402 and 0603**. Consequently:

- Use unequal pad/trace connection geometry as a **soft thermal-asymmetry cost**, not a validated yield predictor.
- Retain package-specific pad and stencil requirements; do not force equal copper by damaging a required high-current connection.
- Do not infer that perpendicular-to-conveyor placement compensates for asymmetric thermal mass.

**Thermal relief is feature-specific.** The commonly repeated **four spokes, 8 mil width, 10 mil gap** is an author recommendation in Altium's thermal-relief discussion, not a directly verified IPC requirement here. Class (b); board copper, current and solder process remain conditions. No original IPC-2221/2222 clause establishing a universal spoke count/width/gap was verified. [13]

Conversely, TI's exposed-pad guidance recommends solid thermal-via connections rather than web/spoke relief for the relevant heat path. That contradicts “put thermals on every plane-connected feature”; it does not contradict using relief to solder an appropriate through-hole pin. Follow the exact package application note before applying a global zone setting. [14][23][24]

No generally applicable **millimetre distance from hot parts** to electrolytics, crystals, temperature sensors or references was verified. A thermal resistance/airflow/enclosure model and the component's permitted operating temperature or accuracy drift are needed. A fixed radius would misrepresent both heat flow through copper and air heating. The requested complete numeric thermal rules therefore remain partly class (c), and IPC-7525 stencil requirements and IPC-A-610 acceptance limits were not directly verified as substitutes for layout design rules.

## Grid, silkscreen and release checks

**A placement grid is a tool setting, not an established yield limit in this evidence.** No primary measured support was found for **0.5, 0.25 or 0.1 mm** as a generally superior assembly/routability grid. KiCad's **0.01 mm courtyard grid and 0.05 mm courtyard line width** are library drawing conventions, not component-placement requirements. Allow off-grid placement when mechanical or electrical constraints require it. [3]

The best directly verified legend specification is JLCPCB's silkscreen specification, originally October 25, 2023, updated **December 8, 2026**, no numbered revision. Class (a), selected fabrication process:

| Printing condition | Minimum text height | Minimum stroke | Clearance reference |
|---|---:|---:|---|
| Standard | 1.0 mm | 0.15 mm | ≥0.15 mm from mask opening |
| Optional high precision | 0.8 mm | 0.10 mm | Confirm selected process's clearance |
| Hollow/outlined font | 1.5 mm | 0.20 mm | Confirm final outline geometry |

Its safer clearance recommendation is **0.25 mm**. Crucially, the clearance is to the **mask opening**, not simply copper: a 0.05 mm mask expansion plus 0.15 mm silk gap needs 0.20 mm copper-to-silk separation in that example. The expansion is illustrative, not a universal mask setting. [7][7][7][7]

KiCad 10 PCB Editor documentation, documentation dated November 12, 2026, describes checks for text dimensions, silk-to-silk and silk-to-mask clearance. Configure those constraints to the selected supplier. This is not verification of the meaning, visibility after assembly or completeness of a polarity/function/test-point legend. [11]

| Release issue | Appropriate treatment beyond ordinary board DRC |
|---|---|
| Missing or ambiguous polarity/pin-1 mark | Semantic check plus assembly drawing review; Bittele asks for visible diode/capacitor/pin-1 indications |
| Connector function or test-point label missing | Project-defined semantic rule; no universal primary requirement for every such label verified |
| BOM versus placement disagreement | Compare reference keys, fitted status, quantities, MPNs and board sides |
| Wrong placement rotation | Validate package/pin-1 mapping against assembler convention and an assembly preview |
| Drill versus copper output mismatch | Reimport the actual exported files, overlay and compare registration/content; checking the live PCB is insufficient |

Bittele explicitly warns that generated centroid data can disagree with BOMs or stale Gerbers. It also accepts different zero-rotation conventions when clearly documented. Thus **0° is not a universal physical orientation**, and exporting a valid placement file does not prove a correct assembly. [1][1]

The available KiCad documentation does not establish an exhaustive proof that no plugin, script or later patch can perform these checks. The narrower conclusion is that ordinary geometric DRC is not evidence of semantic or exported-file consistency. Direct fabricator requirements for drill/copper reconciliation and universal connector/testpoint labeling were not fully verified here.

## Synthesis

The useful distinction is between **supplier acceptance**, **physical risk** and **electrical correctness**. Supplier minima can become hard numeric constraints once the service is selected. Stress, thermal balance and orientation generally belong in costs or warnings until process-qualified. Electrical topology must override aesthetic shortest-path and uniform-orientation preferences.

The following **nine findings are ranked for implementation value**. “Largest uncertainty” identifies what prevents a generic rule from being stronger.

| Rank | Implementable finding / numeric rule | Conditions and evidence class | Largest uncertainty |
|---:|---|---|---|
| 1 | Supplier package-pair gap matrix: e.g. 0.15 mm JLC small chips versus 1.016 mm Bittele passives | Selected assembler/package classification; (a) | Boundary definition and process-specific acceptance |
| 2 | Legend checks: 1.0 mm height, 0.15 mm stroke, 0.15 mm to mask opening | JLC standard process; (a) | CAM changes and actual readability |
| 3 | Separate courtyard from assembly access: 0.25/0.15/0.5/1.0 mm KLC excess | Library conventions; (a), not a fab guarantee | Missing body tolerances and tooling envelopes |
| 4 | MLCC ≥10 mm stress-risk warning; long axis parallel to break | Murata example, not hard universal limit; (a) recommendation | Actual strain, depanel fixture, thickness and capacitor construction |
| 5 | Edge tooling checks: 3.18 mm top, 7.62 mm secondary side | Bittele automated assembly; (a) | Panel rails, fixtures and manual-process exceptions |
| 6 | Wave orientation: InSOP leads perpendicular; exceptional QFP 45° | Wave only, specified packages; (a) | Equipment and footprint-specific thief design |
| 7 | Bottom-side mass/area warning: 30 g/in² ≈0.0465 g/mm² | Historical tin-lead heuristic; (b) for generalized use | Alloy, joint geometry, wetting, thermal profile and safety margin |
| 8 | Constrain return continuity, Kelvin topology and matched lengths; no universal spacing number | Device/interface-specific (a); generic mm limit (c) | Required circuit intent is absent from many PCB files |
| 9 | Copper imbalance and hot-part proximity as costs; no verified universal spoke/gap or thermal-distance number | Thermal symmetry supported; numeric generic limit (c) | Lack of calibrated thermal/yield models |

The first five are supported by directly stated supplier/library numbers; process orientation has explicit primary exceptions; retention and thermal rules need stronger qualification. [2][7][3][4][1][6]

**What remains unverified:** official full-text IPC density-level courtyard tables and universal spacing; a complete package-pair matrix including bare through-hole pins/connectors/tall parts; general selective-nozzle and AOI-angle limits; measured savings from uniform polarity direction; vendor-by-vendor MLCC fault-rate/strain-versus-distance curves; universal lead-free bottom-side retention; measured unequal-copper tombstone curves for 0201/0402/0603; universal hot-part distances; and a yield-optimal placement grid. Paywalled or indirectly quoted IPC material has **not** been promoted to primary confirmation. This is therefore a defensible implementation baseline with explicit gaps, not a complete standards-compliance certification.

## References

1. *Rigid PCB Design For Assembly Guide*. https://www.7pcb.com/Upload_file/DFA_Guidelines.pdf
2. *Minimum Spacing Requirements for SMD Components*. https://jlcpcb.com/help/article/minimum-spacing-for-smd-components
3. *F5.3 Courtyard layer requirements*. https://klc.kicad.org/footprint/f5/f5.3/
4. *Strain Crack Mechanism and Preventive Measures for Multilayer Ceramic Capacitors | Murata Manufacturing Articles*. https://article.murata.com/en-global/article/strain-crack-mechanism-and-preventive-measures-for-mlcc
5. *What kind of layout helps prevent chip multilayer ceramic capacitors from cracking? | Murata Manufacturing Articles*. https://article.murata.com/en-us/article/layout-helps-prevent-chip-mlcc-from-cracking
6. *InSOP-24 and HSOP-28 Wave Soldering Design Guide*. https://www.power.com/sites/default/files/documents/an-79_wave_soldering_guidelines_insop_hsop_packages.pdf
7. *How to Design PCB Silkscreen: Min Size, Pad Gap & CAM Rules*. https://jlcpcb.com/blog/character-design-specifications
8. *AN-1142: Techniques for High Speed ADC PCB Layout | Analog Devices*. https://www.analog.com/en/resources/app-notes/an-1142.html
9. *A Study of 0201's and Tombstoning in Lead-Free Systems, ...*. https://www.electronics.org/system/files/technical_resource/E9%26S07_02.pdf
10. *Determination of the allowable load on components leads in upside down reflow : ITW EAE Support Center*. https://support.itweae.com/support/solutions/articles/42000072294-determination-of-the-allowable-load-on-components-leads-in-upside-down-reflow
11. *PCB Editor*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.pdf
12. *AM62x DDR Board Design and Layout Guidelines (Rev. C)*. https://www.ti.com/lit/an/sprad06c/sprad06c.pdf?ts=1796895228600
13. *Thermal Relief Design Guide | Altium Resources*. https://resources.altium.com/p/thermal-relief-design
14. *QFN and SON PCB Attachment (Rev. C)*. https://www.ti.com/lit/an/slua271c/slua271c.pdf
15. *Component Candidacy of Second Side Reflow with Lead- ...*. https://www.jstage.jst.go.jp/article/matertrans/47/6/47_6_1577/_pdf/-char/en
16. *Preventing Flex Cracks in MLCCs: How Solder Land Dimensions and Circuit Wiring Patterns Contribute towards Stress to MLCCs | TDK*. https://product.tdk.com/en/techlibrary/solutionguide/mlcc_flex-crack-land-pattern.html
17. *Ceramics FAQ and Application Guide*. https://yageogroup.com/content/Resource%20Library/Product%20Guide-Catalog/KEMET-Ceramics-FAQ-and-Application-Guide.pdf
18. *MULTILAYER CERAMIC CAPACITORS*. http://samsungsem.com/resources/file/global/support/product_catalog/MLCC_2512.pdf
19. *MLCC with FLEXITERM®*. https://datasheets.kyocera-avx.com/FlexitermMLCC.pdf
20. *AN-136: PCB Layout Considerations for Non-Isolated Switching Power Supplies | Analog Devices*. https://www.analog.com/en/resources/app-notes/an-136.html
21. *PCB Layout Essential Check sheet for Switching Regulator*. https://fscdn.rohm.com/en/products/databook/applinote/ic/power/switching_regulator/swregpcb_layout_essentialchecksheet_an-e.pdf
22. *AN-1119: Printed Circuit Board Layout Guidelines for Step-Down Regulators, Optimizing for Low Noise Design with Dual Channel Switching Controllers | Analog Devices*. https://www.analog.com/en/resources/app-notes/an-1119.html
23. *AN72845 Design Guidelines For Infineon Quad Flat No Lead (QFN) Packaged Devices*. https://www.infineon.com/assets/row/public/documents/30/42/infineon-an72845-design-guidelines-for-infineon-quad-flat-no-lead-qfn-packaged-devices-applicationnotes-en.pdf
24. *QFN Layout Guidelines*. https://www.ti.com/lit/an/sloa122/sloa122.pdf?ts=1793014985603
