# Deterministic Power-Board Routing With Defensible Insulation Safety

## Executive Summary

- **Versioned Safety Profiles Come First**: IEC 60664-1 is now the **2020+AMD1:2025 consolidated edition 3.1**, while IEC 62109-1 edition 2 was published on **27 November 2026** and updates insulation requirements. A router cannot safely treat an old, anonymous spacing table as a universal rule -> store the applicable product standard, edition and construction assumptions with every insulation requirement. [8][18]
- **Creepage Is Not Enlarged Clearance**: A sufficiently wide groove changes the surface path; a groove narrower than the applicable minimum width X is treated as bridged. Air clearance remains a separate requirement -> implement two independent geometric checks rather than increasing the ordinary copper-clearance radius. [19]
- **KiCad Is Necessary, Not a Complete Safety Oracle**: KiCad 9 introduced creepage DRC, and KiCad 10 documents a minimum creepage constraint between different-net copper. A reported development-build defect misses a roughly **3.0 mm** path against a **5.0 mm** requirement around complex NPTH slots -> retain independent geometry checks and add adversarial insulation fixtures. [23][1][20]
- **Do Not Assume Stable KiCad 11 Semantics**: The established release at the cutoff is **11.0.0 RC1**, announced on **16 December 2026**, not a verified stable release -> pin the exact executable and source revision used for acceptance testing. [22]
- **Current Capacity Is a Coupled Thermal Problem**: In a published coupon experiment, a 200 mil trace carrying **8.55 A** measured **40.5 C** at the trace and **44.5 C** at its single via. Other coupons had cooler vias than traces -> reject universal amperes-per-via rules and calibrate the existing thermal/DC work against construction-specific measurements. These measurements do not validate a 300 A board. [4]
- **More Copper Can Make GaN Behavior Worse**: Infineon's September 2025 application note reports instability and slower turn-on after adding **10 pF** from a high-side gate to ground -> add switching-node, shielding and parasitic-capacitance constraints instead of maximizing copper area indiscriminately. [6]
- **Coating Is a Qualified Construction, Not a Checkbox**: IEC 60664-3 distinguishes protection that improves the microenvironment from protection treated similarly to solid insulation -> do not reduce distances merely because solder mask, coating or potting is drawn in the design. [16]
- **The Best Additions Are Safety Models and Witnesses**: Pairwise insulation contracts, surface-path geometry, hardware envelopes and fault-energy checks are materially different from the already planned gate-loop, thermal, DC and fabrication work. They should prevent unsafe optimization; they should not be presented as a demonstrated cure for the fine-pitch and BGA routing failures in the supplied context.

## 1. Insulation Rules Need Explicit, Edition-Specific Meaning

### Separate air, surface and solid insulation

The engine should represent three different questions:

1. **Clearance**: Is the shortest relevant path through air sufficient for the applicable electrical stress and environment?
2. **Creepage**: Is the shortest qualifying path over an insulating surface sufficient for the applicable working voltage, pollution and material?
3. **Solid insulation**: Does the dielectric construction, including internal PCB insulation or a qualified cemented/potted construction, meet its applicable requirements?

Working voltage is the highest RMS AC or DC voltage across the insulation under the relevant operating conditions. Creepage selection uses working voltage and material/environment information; clearance selection also needs peak and transient/impulse information. Mains impulse selection depends on nominal supply voltage and overvoltage category, not simply the largest voltage appearing in a net name. [9]

The insulation purpose must also be explicit. **Functional insulation** serves operation rather than protection against electric shock; **basic insulation** supplies one protective level; **supplementary insulation** is independent additional protection; **double insulation** combines basic and supplementary insulation; **reinforced insulation** is a single system providing protection equivalent to double insulation. Do not implement reinforced insulation as an unconditional multiplication of every distance by two. [9]

A useful rule record therefore contains the two domains, working RMS/DC voltage, repetitive peak voltage, transient/impulse requirement, overvoltage category where applicable, pollution degree, material group/CTI, altitude, insulation purpose, construction type, applicable standard/edition and the provenance of each value. This is a proposed data architecture, not a claim that KiCad already provides those semantics.

### Which standards govern which decision?

| Standard and established edition | Scope and significance | Consequence for this engine | Public evidence versus paid requirements |
|---|---|---|---|
| **IEC 60664-1:2020+AMD1:2025, edition 3.1**; published 6 May 2025 | General insulation coordination for equipment up to **1,000 V AC or 1,500 V DC**, frequencies up to **30 kHz**; guidance addresses operation above the base altitude range. [8] | A foundational profile, but not a substitute for an applicable product standard. SiC/GaN frequency and waveform applicability require separate attention. | Official scope and edition metadata are public. Current normative tables and detailed measurement cases require the standard. The catalog identifies altitude correction in **Table F.10**. [8] |
| **IEC 62368-1:2023, edition 4.0**; 26 May 2023 | Audio/video, information and communication technology equipment. [14] | Use its equipment-specific safeguards and insulation requirements when the product is within scope; do not substitute a generic industrial spacing table. | Public catalog establishes scope and edition, not all numerical requirements. |
| **IEC 61010-1:2010+AMD1:2016, edition 3.1**; consolidated publication 10 January 2017 | Measurement, control and laboratory equipment. The catalog notes rewritten insulation requirements in clause 6.7. [10] | Relevant to instrumentation and isolated measurement products; select the appropriate equipment and circuit conditions. | Exact construction and spacing decisions require the applicable full standard and relevant particular standards. |
| **IEC 60601-1:2005+AMD1:2012+AMD2:2020, edition 3.2**; 20 August 2020 | Medical electrical equipment basic safety and essential performance; collateral and particular standards can modify requirements. [12] | Keep medical protection requirements distinct. Do not translate an ordinary basic/reinforced flag into a medical approval claim. | The reviewed public catalog does not establish the required MOOP/MOPP numerical mappings. |
| **UL 840, edition 3-2005, reaffirmed 7 July 2026** | Alternate insulation-coordination treatment of air and surface spacing. Reaffirmation makes no technical changes. Applicability depends on the end-product standard referencing it. [11] | Do not offer UL 840 as an unrestricted alternative selected merely because it gives a smaller distance. | Public scope is readable. The reviewed scope does not supply a complete solid-insulation procedure. [11] |
| **IEC 61800-5-1:2022, edition 3**; 31 August 2022 | Adjustable-speed power-drive systems and elements; covers electrical, thermal, fire, mechanical and energy hazards. [17] | Motor-drive profiles must include more than copper spacing and should identify the relevant drive-system boundary. | Full product-specific insulation requirements are paid material. |
| **IEC 62109-1:2026, edition 2**; 27 November 2026 | PV power-conversion equipment, including systems not exceeding **1,500 V DC and 1,000 V AC** within its stated scope. Supersedes the 2010 first edition and updates clearance, creepage and insulation. [18] | This is a material cutoff-date change. A calculator based on 2010 cannot be represented as implementing the current edition without comparison. | Current detailed tables were not established from the public material reviewed. |
| **IPC-2221C**, December 2023; successor to IPC-2221B | Generic printed-board design. Its public contents list electrical clearance, creepage and conductor spacing. [13] | Useful manufacturing/design guidance, not an automatic replacement for the applicable equipment safety standard. | The free contents are not the numerical tables. |
| **IPC-9592B**, January 2013 | Power-conversion-device requirements. IPC's revision table marks it **no longer maintained**. [15] | Preserve its identity when a project contract invokes it; do not label it a currently maintained universal power-board safety rule. | TI's free tutorial discusses its spacing treatment, but this review does not establish a complete current implementation from the paid document. [9] |

The important distinction is between an applicable equipment requirement and generic board-design guidance. Store the selected authority; do not silently choose the smallest result across standards.

### CTI, pollution, altitude and construction

TI's March 2024 tutorial explains CTI and material groups, as well as pollution-degree and altitude effects. Its comparison is useful engineering education, but it predates the consolidated 2025 IEC 60664-1 edition and the November 2026 IEC 62109-1 revision. In particular, its older altitude-table references must not be copied into a rule database under the current table number. [9][8]

Require the actual laminate/material qualification rather than assigning a universal CTI to "FR-4". Likewise, pollution degree is an environmental/construction input, not something the router can infer from a board outline. Inner-layer conductor separation belongs to a dielectric-construction model: a two-dimensional copper gap on an internal layer is not automatically an exposed-surface creepage path. [9]

IEC 60664-3:2016, edition 3, provides the relevant framework for coating, potting and moulding. It distinguishes **type 1 protection**, which improves the microenvironment, from **type 2 protection**, treated similarly to solid insulation, and includes qualification requirements and tests. A generic solder-mask layer is not evidence that either qualified construction exists. [16]

For cemented joints, adhesive interfaces, voids and multilayer constructions, the safe software response is a construction-specific requirement or an unresolved item. The exact current-edition measurement and qualification provisions for these cases were not established in the reviewed public excerpts; no reduced-distance rule is asserted here.

### Slots and grooves: preserve the minimum-width test

The freely readable Bourns paper states the essential geometry: when groove width is **at least X**, the creepage path follows the contour; when it is **less than X**, the groove is treated as bridged directly across. It reproduces examples identified as examples 10 and 11 of IEC 60664-1:2007. [19]

This has two implementation consequences. First, a narrow milling feature must not automatically earn its entire detour as creepage. Second, a slot that lengthens a surface path does not necessarily increase the direct air clearance between its opposing conductors. A checker must report both witnesses.

**No numerical X table is reproduced here.** Public explanatory sources give values, but this review did not establish the current governing edition and exact normative table identifier sufficiently to meet the requested quotation standard. The same limitation applies to exceptions for particular groove shapes, the exact treatment of cemented joints and any reduced-X exception.

### Free material that is useful, and its limits

- **TI SLUP419, March 2024** is a free, citable comparison with worked examples, figures and references to the underlying tables. [9]
- **Bourns' creepage/clearance white paper** is a free source for illustrative surface-path figures and the width-X concept. Its publication date was not established here. [19]
- **IPC's revision table and IPC-2221C contents** freely establish revision status and the existence of relevant sections, not numerical compliance. [15][13]

One properly bounded numerical example is useful: TI reproduces **IPC-2221B, Table 6-1**, for a **400 V** example with **0.25 mm internal**, **2.5 mm uncoated external** and **0.8 mm coated external** conductor spacing. These are an illustration of the older IPC table, not a current IEC product-safety recommendation or permission to apply an arbitrary coating. [9]

Free web calculators were located, but their full edition mapping and algorithms were not validated. Use them as secondary cross-checks only; the free TI and Bourns explanations are more defensible citations than an unidentified calculator result.

## 2. KiCad and Other Tools: What Is Actually Established

### KiCad 9, 10 and 11 are not interchangeable evidence

| Version/source | Established behavior | Not established by that evidence |
|---|---|---|
| **KiCad 9.0**, release 20 February 2025 | Release notes introduce creepage DRC. The manual defines `creepage` as a **minimum-only** constraint between copper items on different nets and describes highlighting the violating path. [23][5] | The retrieved release documentation does not define a net-class operating-voltage field or fully specify groove-width, three-dimensional edge and hole semantics. |
| **KiCad 10.0**, release 20 March 2026 | The manual likewise documents the minimum creepage constraint and a minimum surface-creepage setting. The release adds a graphical editor compatible with the existing custom-rule language. [3][1] | A graphical rule editor is not evidence of a new insulation-coordination solver. The reviewed net-class property list does not document an operating-voltage field. [1] |
| **KiCad 11.0.0 RC1**, announced 16 December 2026 | A release candidate is available for testing. [22] | A stable 11 release and its exact final creepage semantics are not established. The announcement does not document a creepage or net-voltage change. [22] |
| **Rolling KiCad Doxygen source** | The provider processes net pairs and copper layers, builds board-outline/edge geometry, subtracts NPTH openings and passes a minimum-groove-width setting to its graph. It reports a violation when the computed distance is **less than** a positive minimum. [2] | Rolling documentation is not proof of the code shipped in 9.0, 10.0 or an arbitrary 11 build. An all-copper-layer loop does not establish full three-dimensional surface or solid-insulation checking. |

The manual's condition system can scope a creepage constraint to classes or other matching objects. That allows a project to express, for example, a primary-to-secondary distance, but it does not establish that KiCad derives that distance from working voltage, CTI, pollution degree or a product standard. The reviewed net-class listing also supplies no basis for claiming automatic net-voltage semantics. [5][1][24]

The rolling implementation considers board outlines and NPTH geometry, including slots. However, the reviewed evidence does not establish an exhaustive version-specific contract for plated holes, component-body surface paths, board-thickness traversal around every edge, cavities or cemented joints. Nor does the internal name of a realtime-related flag prove that the interactive router enforces all creepage constraints during every routing operation. [2][27]

### Case study: a slot-path false negative

KiCad issue 24523 describes a complex path around NPTH slots where an approximately **3.0 mm** creepage path is not reported against a **5.0 mm** requirement. The affected build identified in the report is **10.99.0-1265-g688bc4b1f6 on Windows 10**. This is evidence of a specific reported failure, not proof that every stable KiCad version has the same defect. The reviewed issue extract does not establish its current resolution status. [20]

For this engine, the useful outcome is a regression requirement: preserve a board with the same geometric failure pattern, store the expected shortest-path witness and test both the engine's checker and the pinned KiCad build. Merely requiring agreement between two implementations is insufficient if both miss a shorter path.

### Commercial and open-source comparison

| Tool | Publicly documented mechanism | Important limitation or uncertainty |
|---|---|---|
| **Altium Designer**, documentation updated 26 November 2026 | Creepage includes unplated holes, cutouts and paths around the board edge; documented online, batch and autorouting support. It treats equality to the configured distance as a violation. [28] | It documents ignoring intermediate copper objects such as pads, not propagating the check to other layers, and treating long narrow slots as barriers **regardless of width**. That last behavior cannot be assumed equivalent to a standard's width-X rule. Online/batch checking is not enabled by default. [28] |
| **Cadence Allegro X**, EMA tutorial updated 8 August 2024 | Constraint Manager assigns creepage/clearance sets to nets and intra-/inter-group relationships; a vision tool displays checks. The tutorial uses NPTH slots/cutouts as corrections. [29] | The public tutorial is not a complete normative definition of groove width, all edge paths or three-dimensional construction. |
| **Siemens Xpedition**, 7 May 2021 article | A user-defined CreepageSlots layer represents features such as slots or cavities; routing obstacles can be associated with slots. [26] | Exact voltage derivation, shortest-path algorithm and standard-specific X semantics are not established in that article. |
| **HyperLynx Safety** | No sufficiently specific public source was established here for a product/checker with the exact creepage, voltage-inference and three-dimensional semantics requested. | Do not substitute a functional-safety-analysis article for evidence of electrical insulation checking. The reviewed Siemens article discusses functional safety, not these detailed creepage semantics. [21] |
| **Zuken** | Its public webinar describes creepage checking with an IPC-2221 focus and references other standards. [25] | The summary does not establish exact slot, hole, edge, voltage or layer behavior. [25] |
| **Creepage-Checker**, open-source KiCad plugin | Repository identifies **GPL-3.0**, KiCad 10 ActionPlugin operation, net-pair selection and entered creepage or working-voltage lookup. It claims support for board edges, NPTH slots and related geometry. [30] | These are project claims, not independent qualification. Exact standard edition/table coverage and width-X compliance were not established. A documented positional display offset must not be confused with a distance error. [30] |

These tools are useful behavioral comparators, but they are not interchangeable reference oracles. In particular, Altium's documented narrow-slot treatment and a standard's minimum-width rule expose a concrete semantic divergence rather than a mere implementation-performance difference.

### Voltage assignment and non-LLM domain inference

The documented workflows above rely on designer-assigned net groups, classes or explicit net pairs and distances. The open-source plugin offers a working-voltage input; Allegro's tutorial distinguishes within-group and between-group constraints. Neither establishes complete automatic inference of insulation barriers from an arbitrary PCB netlist. [29][30]

A suitable **proposed**, deterministic assistant would use a typed component-pin graph:

- Annotate transformer windings, optocoupler sides, isolator channels and isolated-converter ports with explicit pin partitions and certified insulation data.
- Keep a Y capacitor as a capacitive connection across domains, not a galvanic union.
- Propagate bounded voltage intervals through explicitly modeled operating states; do not infer a safety voltage merely from a rail name or one simulation trace.
- Require approval of the resulting barrier graph and leave unsupported components or operating states unresolved.

No reviewed publication establishes this complete method as a validated, general PCB insulation-barrier inference algorithm. Voltage-propagation patents were located, but that is not sufficient evidence of applicability to this problem. Build this as annotation assistance with traceable reasons, not automatic safety sign-off.

## 3. Routing and Placement Must Use Surface Geometry

### A surface-distance oracle is the missing primitive

Ordinary obstacle inflation works for an ordinary planar clearance metric. Creepage needs a shortest admissible path over the relevant insulating surface, with cutouts, edge geometry and the governing groove interpretation. A large Euclidean clearance can be conservative on a flat surface, but it cannot correctly exploit a useful slot or distinguish a qualifying groove from a nonqualifying narrow feature. The public groove examples and KiCad's surface-graph approach support this distinction. [19][2][27]

For the existing grid A* router, keep the grid as a search representation and add a separate surface-distance feasibility oracle. It should evaluate a proposed conductor against barrier-side conductors and produce a witness path when invalid. Initially use it on candidate segments or completed local repairs; only optimize its frequency after correctness is established. This is a proposed engineering approach, not a published throughput result.

An admissible placement must maintain both the required air gap and the surface path. A slot can improve the latter without fixing the former. Routes under an isolator should be permitted only on explicitly allowed sides and layers, with package pin partitions and construction constraints; an isolator body is not an excuse to remove the primary-secondary barrier.

### Case study: adding a slot changes several constraints

The Allegro tutorial corrects a creepage problem by adding an NPTH slot or cutout. Xpedition's documented approach also associates creepage slots with routing obstacles and fabrication information. These are concrete documented workflows, but neither source supplies a measured gain for a fully automatic isolation-slot synthesis algorithm. [29][26]

For an automatic proposal, the engine must check cutter diameter, finished slot width, end radius, board-edge webs, mounting loads, component support, copper-to-mill tolerance and both air and surface distances. An initially attractive slot must be rejected if its manufactured width does not qualify, its endpoint permits a shorter surface path, or it removes necessary mechanical support. Keep cutout creation opt-in and emit a fabrication change for approval rather than silently modifying the outline.

### Placement constraints beyond copper-to-copper spacing

| Feature | Proposed constraint representation | Why ordinary planar DRC is insufficient |
|---|---|---|
| Primary-secondary barrier | Explicit region boundary plus allowed component crossings and layer restrictions | Copper may violate the intended barrier without violating a generic net-class rule. |
| Board edges and mounting holes | Surface paths plus conductive hardware envelopes | A screw, washer, standoff or chassis can be a nearer conductive endpoint than another PCB net. |
| Heatsinks | Three-dimensional conductive envelope, mounting tolerance and electrical potential | Wolfspeed explicitly discusses increasing terminal-to-heatsink spacing by changing the heatsink geometry. [7] |
| Inner layers | Stackup dielectric and insulation-construction requirements | Internal separation is not automatically external creepage. [9] |
| Under-isolator routing | Package-specific allowed regions, pin partitions and surface constraints | Board-level distance and component insulation are different requirements. |
| Slots and grooves | Finished geometry, qualifying-width rule and surface-path witness | A long but too-narrow feature cannot automatically receive full creepage credit. [19] |

The low-risk implementation sequence is checker first, routing constraint second, geometry-generating optimizer last. No quantitative completion-rate improvement for the supplied board corpus is supported by the reviewed literature.

## 4. High Current: Check the Whole Conductive and Thermal Path

### Case study: why a fixed current-per-via number fails

Brooks and Adam's article, published **26 November 2019**, combines simulation with physical coupons. The described construction uses 60 mil FR-4, nominal base and plated copper, six-inch traces split between the top and bottom, and a single 10 mil diameter via. The assembly is tested in a specified still-air mounting arrangement. [4]

The measured results differ with the connected trace. A narrow trace can heat its via; a wider, cooler trace can leave the via warmer than the adjacent conductor. The article explains heat transfer between the via and surrounding copper and cautions against interpreting the result as permission to abandon conservatism. [4]

| Measured coupon | Current | Trace temperature | Via temperature | What the result establishes |
|---|---:|---:|---:|---|
| 27 mil trace | 4.75 A | 66 C | 64.5 C | Via and trace temperatures are coupled. [4] |
| 27 mil trace | 6.65 A | 114 C | 109 C | The connected narrow trace is hotter in this construction. [4] |
| 200 mil trace | 4.75 A | 30.5 C | 31.5 C | A wider trace changes the thermal balance. [4] |
| 200 mil trace | 8.55 A | 40.5 C | 44.5 C | The via becomes the warmer measured location. [4] |

These are measured temperatures for particular coupons, not allowable temperature rises, universal via ratings, via-array validation or evidence of 300 A capability.

### IPC-2152 is an input, not a universal router formula

IPC's revision table lists IPC-2152's original publication in **August 2009** and marks it **no longer maintained**. That status is not the same as withdrawal or proof that its data are unusable. It does mean the engine should not market an unqualified formula as a newly maintained universal standard. [15]

For the requested 1-3 mm tracks and 10-300 A range, width alone cannot determine acceptance. The proposed checker needs finished copper thickness, layer distribution, barrel plating, connection resistance, current waveform, ambient and enclosure conditions, cooling boundaries, allowable temperatures and uncertainty margins. The already planned DC and thermal solvers are the appropriate foundation; the new work is construction-aware validation and explicit missing-data handling, not another generic width calculator.

### What the router may choose, and what requires qualification

| Subject | Router may optimize | Checker or external evidence must establish |
|---|---|---|
| Parallel layers and via arrays | Current transfer locations, connection topology and candidate via distribution | Finished barrel copper, current sharing, thermal coupling and construction-specific temperature limits. No qualifying measured array dataset was established here. |
| Thermal vias | Copper connection and placement subject to electrical barriers | Package/TIM construction and measured thermal behavior. Thermal vias must not accidentally connect across insulation domains. |
| Pad neck-downs | Minimize constriction length and improve current spreading | Local resistance, current density, temperature and pad/component limits; nominal track width is insufficient. |
| Heavy copper, 2-6 oz | Use a manufacturer-specific geometry profile | Finished thickness, etch compensation, minimum spacing, tolerances and stackup capability. No universal spacing values are asserted here. |
| Busbars | Reserve attachment regions and route PCB interfaces | Bar material, joints, contact resistance, mechanical support and fault loading. The router cannot invent an approved busbar construction. |
| Press-fit and screw terminals | Maintain pad, hole, access and current-path geometry | Manufacturer ratings, hole tolerances, torque, contact resistance and thermal derating. |
| Added solder over mask openings | Generate an explicitly requested opening | Qualified added cross-section, process control and repeatability. Give no current-capacity credit to an unspecified solder bead. |
| Fault and fusing behavior | Identify vulnerable path constrictions and preserve protective separation | Fault waveform, source impedance, protective-device clearing behavior and a validated transient model. |

IPC-2221C's public contents explicitly include surge-current material and an example algorithm, but the contents do not provide the algorithm or demonstrate its applicability to a particular short circuit. [13]

**Onderdonk and Preece are not implemented or endorsed here as sign-off formulas.** Their exact equations, assumptions and validation against the requested constructions were not established in the reviewed evidence. A steady-state DC temperature solution is likewise not a short-circuit-withstand result. Add a separate fault-energy contract before claiming protective coordination.

## 5. SiC, GaN and Isolated Measurement Need Capacitance Constraints

### Case study: Wolfspeed balances current copper against switching-node area

Wolfspeed's **PRD-06752, revision 01, September 2024** recommends keeping the switching node small and only as wide as required for current. It also separates sensitive gate/control routing from high-dv/dt conductors and discusses source-referenced shielding under gate-drive circuitry. [7]

The same note discusses package creepage, elliptical rather than rectangular pad geometry and terminal-to-heatsink spacing. This creates a useful design tension: increasing copper for current and heat can increase switching-node exposure, while a pad shape chosen for manufacturing or fields must still satisfy all spacing constraints. The note supplies layout guidance, not measured performance gains for an automatic router. [7]

For this engine, the genuinely new constraint is a **switching-node area and coupling budget**, not another gate-loop audit. A limited high-voltage corner audit can extend the already planned teardrops, but it must not be advertised as partial-discharge qualification.

### Case study: Infineon shows why a grounded shield is not universally safe

Infineon's **AN151809, version 2.0, 11 September 2025**, treats the PCB and heatsink as parasitic capacitance structures. It recommends compact switching-node copper and discusses quiet or driven shielding, including the need to keep inappropriate ground references away from the high-side gate. [6]

Its example adds **10 pF from high-side gate to ground**, producing slower turn-on and instability/oscillation. This is concrete counterevidence to a blanket rule that an extra grounded layer is always beneficial. A heatsink also interacts electrically with nearby switching structures; its role is not purely thermal. [6]

The proposed checker should therefore classify nets by switching behavior, identify overlap and proximity to sensitive nets, and estimate or bound relevant capacitances from stackup and geometry. A first-order displacement-current estimate can guide review, but it is not a substitute for a validated field model or waveform measurement.

### Additional rules worth representing

- **Barrier capacitance**: budget intentional and parasitic coupling separately. A Y capacitor must remain distinguishable from unwanted copper overlap.
- **High-dv/dt exclusion regions**: apply to sense and control nets, with explicit exceptions, rather than relying only on a large generic clearance.
- **Heatsink and shield potential**: model the actual electrical reference and tolerance envelope; do not assume every metal object is ground.
- **Rounded high-voltage features**: offer bounded pad/corner changes and audit sharp features, while preserving clearances and manufacturing constraints. Wolfspeed's pad guidance supports this limited feature, not an entire curved-routing replacement. [7]
- **Partial discharge, coating and potting**: require construction and qualification evidence. Two-dimensional rounded geometry cannot establish freedom from voids or certify a potted assembly. IEC 60664-3's distinction between protection types reinforces the need for process qualification. [16]

### Requested vendor coverage and its actual strength

| Vendor | Evidence established in this review | Date status and limitation |
|---|---|---|
| Infineon | AN151809 v2.0, GaN layout/capacitance/shielding guidance and the 10 pF example. [6] | **11 September 2025**. |
| Wolfspeed | PRD-06752 rev01, SiC layout, switching-node area, pad and heatsink guidance. [7] | **September 2024**. |
| TI | SLUP419, insulation-coordination tutorial and worked comparisons. [9] | **March 2024**; not a complete substitute for WBG-specific layout evidence. |
| ADI | AN-0971 and AN-1109 were located. | Their dates and detailed technical recommendations were not established here; no conclusions are attributed to them. |
| onsemi | AND9949 and TND6415 were located. | Dates and detailed recommendations not established here. |
| ST | STGAP2S and STGAP1AS material was located. | These are datasheet leads; a dated application note satisfying the requested coverage was not established. |
| GaN Systems | GN005 and GN001 were located. | Dates and contents were not sufficiently established; dates are not inferred from filenames. |
| EPC | Layout application-note/presentation leads were located. | Dates and detailed recommendations not established here. |
| Navitas | AN010 thermal-management lead was located. | Date and detailed recommendations not established here. |
| Power Integrations | Gate-driver technical-paper/design-support leads were located. | A suitable dated application note was not established here. |

The report consequently supports specific recommendations from three requested vendors, not a completed ten-vendor application-note comparison. The remaining leads are listed in References without treating them as technical evidence.

## 6. Public Power-Board Corpus: Candidates Are Not Yet Admissions

A public repository is not automatically a licensed, reproducible test fixture. Each admitted revision should include a hardware licence, immutable commit, native board/project/rule files, file-format or generator version, copper-layer count, documented operating voltage/current, baseline DRC disposition and the presence or absence of custom creepage constraints.

The following repositories were identified as candidates, but the required metadata were not established from inspected repository files in this review. **None is represented here as a verified corpus admission.** In particular, do not infer a battery voltage from a cell-count name without chemistry and operating limits, or a board's safe rating from a project title.

| Candidate repository URL | Licence | KiCad version | Layers | Documented voltage | Custom creepage rules |
|---|---|---|---|---|---|
| https://github.com/LibreSolar/bms-c1 | Not established | Not established | Not established | Not established | Not established |
| https://github.com/LibreSolar/mppt-2420-hpx | Not established | Not established | Not established | Not established | Not established |
| https://github.com/owntech-foundation/TWIST | Not established | Not established | Not established | Not established | Not established |
| https://github.com/owntech-foundation/micro-inverter | Not established | Not established | Not established | Not established | Not established |
| https://github.com/PionixPublic/reference-hardware | Not established | Not established | Not established | Not established | Not established |
| https://github.com/craigg96/vesc6_open_hardware | Not established | Not established | Not established | Not established | Not established |
| https://github.com/mcbridejc/HV_Amplifier | Not established | Not established | Not established | Not established | Not established |

The cheapest useful corpus addition is not many unqualified downloads. It is a small number of fully documented revisions spanning battery current transfer, mains isolation and fast-switching power stages, supplemented by synthetic adversarial fixtures for geometry that real boards may not exercise.

## 7. Synthesis: Four Different Problems Must Not Be Collapsed

| Approach | Mechanism | Scope | Main trade-off | Evidence and appropriate role |
|---|---|---|---|---|
| Ordinary clearance DRC | Direct geometric separation | Air/copper-spacing constraints within the modeled geometry | Fast and familiar, but does not represent qualifying surface detours | Necessary baseline, not complete insulation coordination. |
| Surface-path creepage DRC | Shortest path over modeled insulating surfaces | Slots, cutouts and edges to the extent modeled | More geometric complexity; wrong slot semantics can produce false confidence | Supported by KiCad source, vendor documentation and groove examples, with a concrete reported KiCad failure case. [2][19][20] |
| Construction-aware insulation checking | Pairwise stress plus material, altitude, protection and product-standard profile | Air, surface and solid-insulation requirements | Requires authoritative input and edition control; cannot be inferred from geometry alone | Required to distinguish IEC/UL/product-specific obligations and qualified coating constructions. [11][16][18] |
| Coupled electrical/thermal/fault checking | Resistive, thermal, capacitive and transient models | Current paths, switching behavior and fault response | More data and validation effort; steady-state accuracy does not establish transient safety | Measurements show via/trace coupling; Infineon's example shows parasitic capacitance can reverse an apparently helpful layout change. [4][6] |

Three tensions determine the architecture.

**First, tool agreement is weaker than correctness.** Altium documents a slot-width treatment that differs from the width-X concept, while KiCad has a reported complex-slot false negative. Use tools as independent comparisons, but retain explicit path witnesses and standard-specific acceptance fixtures. [28][19][20]

**Second, thermal and switching objectives can oppose each other.** Wider copper can reduce resistance and spread heat, yet switching-node copper and nearby grounded structures introduce capacitance. Wolfspeed and Infineon support optimizing the electrical role of copper, not maximizing its area globally. [7][6]

**Third, standard freshness and reproducibility are different requirements.** A 2024 tutorial can be an excellent explanation while still referring to requirements superseded in late 2026. Preserve the exact edition and table provenance, and make any profile upgrade an explicit, reviewable change. [9][18]

For implementation, preserve the existing uniform-grid router initially. Put safety constraints into deterministic feasibility oracles, immutable contracts and transactional candidate evaluation. Use integer/rational geometry where practical, stable ordering and canonical tie-breaks; parallel workers may propose candidates, but a canonical commit order must determine the accepted board. Operation limits should include geometry/graph work, not only A* expansions. These are proposed design requirements for the supplied determinism contract, not reported vendor implementation details.

## 8. Ranked Implementation Plan and Rejection Tests

The expected benefits below are qualitative engineering expectations, not invented completion-rate or runtime benchmarks. All proposals can be implemented locally without cloud services, LLM calls or proprietary runtime dependencies. Licensed standards remain reference requirements, not software dependencies.

**Do not count these as new capabilities:** the thermal/DC solver, loaded-rail sign-off, pours and stitching, gate/commutation-loop audits, Kelvin taps, ordinary fabrication/assembly checks, teardrops and generic fuzzing are already in the context. Several rows below extend those systems with new safety semantics; those overlaps are identified explicitly.

| Rank and novelty | Mechanism and required data | Expected benefit and target boards | Cost, overlap and main risk | Cheapest experiment and clear rejection condition |
|---|---|---|---|---|
| **1. Pairwise insulation contracts - new** | Store domain pair, RMS/DC working voltage, repetitive peak, impulse, environment, insulation purpose, standard/edition and authority. Compile to explicit geometric/construction obligations. Source: TI workflow and the current IEC edition changes. [9][8][18] | Prevents unsafe defaults on all mains, battery-isolation and HV boards. | **Medium**. Extends full custom-rule support, but is not merely parsing more syntax. Risk: false precision from missing inputs. | Annotate one isolated gate-driver fixture with conflicting class and barrier requirements. **Reject** any implementation that silently resolves an unknown or conflict to a passing value. |
| **2. Independent surface-path oracle - new** | Compute and return shortest-path witnesses using qualifying grooves, cutouts, board surfaces and explicit unsupported cases. Needs finished geometry and the profile's width-X rule. [19][20] | Directly addresses creepage false negatives on slotted mains and isolated-drive boards. | **Large**. Complements, not replaces, KiCad DRC. Risk: incomplete three-dimensional modeling or tessellation errors. | Use hand-solvable flat, slot-end, narrow-groove and NPTH fixtures, including the reported failure pattern. **Reject** on any known unsafe false negative or missing shorter witness. |
| **3. Creepage-aware route and placement feasibility - new** | Query the independent oracle during candidate acceptance; enforce explicit primary-secondary barriers and approved component crossings. [2][19] | Allows the router to preserve insulation intent rather than repair it after routing. | **Large**. Builds on existing A*/repair and planned placement. Risk: expensive queries or overconservative blocking. | Add the oracle to one bounded local repair window. **Reject** a candidate if either air or surface constraints fail; defer optimization if no useful feasible route appears within the fixed operation budget. |
| **4. Construction and coating contract - new** | Model exposed surface, internal dielectric, qualified coating/potting type and material provenance separately. Needs stackup and process qualification. [16][13] | Prevents unjustified distance reductions on coated, potted and multilayer HV boards. | **Medium**. Adjacent to fabrication auditing, but adds insulation-construction semantics. Risk: treating a process declaration as verified evidence. | Toggle ordinary solder mask versus an explicitly qualified construction. **Reject** if the former alone relaxes safety spacing. |
| **5. Hardware and package isolation envelopes - new** | Include screw/washer/standoff/heatsink envelopes, electrical potentials and assembly tolerances, plus component pin partitions. [7][28] | Finds paths to chassis and hardware missed by copper-only checking. | **Medium to large**. Extends assembly geometry, not just tool-access checks. Risk: incomplete mechanical data. | Place a conductive washer or heatsink edge near a known barrier. **Reject** if the checker ignores the nearer conductive object or assumes it is harmless because it has no PCB net. |
| **6. Switching-node and barrier-capacitance budgets - new** | Bound overlap/proximity by stackup and switching-state annotations; distinguish quiet, switching and driven-shield references. [6] | Adds a missing constraint for SiC/GaN stages and isolated measurement. | **Medium**, with a simple geometric proxy first. Overlaps impedance/field work but not ordinary gate-loop auditing. Risk: presenting a proxy as full EMC prediction. | Perturb a reference layout with extra grounded overlap near the high-side gate. **Reject** if the score always rewards extra ground copper or cannot identify the increased coupling. |
| **7. Isolation-slot proposal planner - new** | Generate bounded milling candidates, then recheck air/surface paths and fabrication/mechanical permissions. Needs cutter geometry and keepouts. [29][26] | May recover board area on slotted isolation barriers without moving components. | **Large**. New outline co-design, not ordinary copper routing. Risk: weakened board or nonqualifying narrow slot. | Enumerate a small fixed set of slots on one fixture. **Reject** every candidate without a verified surface-distance gain, preserved air clearance and explicit mechanical permission. |
| **8. Typed voltage-domain annotation assistant - new, exploratory** | Deterministic pin-partition graph and bounded state propagation; require user approval. Sources establish manual net-group/pair workflows, not a validated inference algorithm. [29][30] | Reduces annotation work on isolated converters, gate drivers and BMS designs. | **Large**. Different from the planned loaded-rail solver. Risk: merging domains through capacitors or misunderstanding switching states. | Use transformer, isolator, Y-capacitor and divider microcircuits. **Reject** automatic sign-off if any unsupported component, unknown state or capacitive crossing becomes a galvanic equivalence. |
| **9. Fault-energy and withstand contract - new** | Associate current paths with source/fault envelopes and protective clearing behavior; evaluate constrictions with a validated transient model. IPC-2221C explicitly includes surge-current material, but its contents alone do not validate a method. [13] | Addresses battery and high-current fault hazards absent from steady-state rail sign-off. | **Large**. Uses the existing DC/thermal foundation. Risk: unsupported model extrapolation or protection assumptions. | Start with an externally characterized coupon and known pulse. **Reject** any passing verdict derived only from a steady-state temperature or an unvalidated named fusing formula. |
| **10. High-voltage feature audit - incremental extension** | Flag sharp pad/copper features and offer bounded pad/fillet changes that preserve distances. [7] | Improves review of HV pads and exposed copper; does not certify partial-discharge performance. | **Small to medium**. Explicit overlap with planned teardrops. Risk: overselling rounded corners. | Compare rectangular and approved rounded/elliptical pad variants. **Reject** a modification if it worsens any required distance or manufacturing rule; reject any PD-free claim based only on geometry. |
| **11. Current-transition qualification - incremental extension** | Add construction-aware neck-down, via-entry and current-sharing diagnostics to the existing DC/thermal solver; calibrate against measured coupons. [4] | Targets layer transitions and terminal bottlenecks on high-current boards. | **Medium**. Not a new thermal solver or generic amps-per-via calculator. Risk: transferring coupon results to unlike constructions. | Reproduce the published coupon ordering of hot spots with documented inputs. **Reject** a universal rating or unsafe underprediction hidden by a nominal track-width rule. |
| **12. Heavy-copper and reinforcement process profiles - incremental extension** | Require finished-thickness/tolerance tables, manufacturer spacing and terminal/joint evidence; give no unspecified solder reinforcement credit. | Makes existing fabrication/assembly audits useful for heavy copper and external conductors. | **Medium**. Mostly an extension of planned fabrication and assembly work. Risk: unsupported generic 2-6 oz rules. | Import one actual qualified manufacturing profile and one terminal specification. **Reject** decisions based only on nominal ounce weight or an unqualified solder opening. |
| **13. Insulation witnesses and adversarial regression pack - incremental extension** | Persist rule identity, input provenance, nearest features and path witnesses; add slot, edge, hardware and equality-boundary fixtures. [20][28][2] | Makes safety failures explainable and guards cross-tool semantic differences. | **Medium**. Extends planned fuzzing/checkpoints/benchmarks with safety-specific artifacts. Risk: tests merely reproducing one implementation's mistake. | Run identical fixtures across platforms/thread counts and both sides of every threshold. **Reject** byte differences, missing known violations or unexplained tool disagreement. |
| **14. Licensed power-corpus admission manifests - new test artifact** | Record immutable revision, hardware licence, native files, version, layers, documented ratings, custom rules and baseline errors. Candidate leads are in Section 6. | Makes battery, mains and WBG regression results reproducible and legally usable. | **Small to medium**. Extends the existing benchmark, not the routing algorithm. Risk: mistaking repository openness for an explicit hardware licence. | Fully qualify one candidate before adding many. **Reject admission** if the licence, board revision, operating conditions or baseline DRC disposition remain unresolved. |

The first seven items provide the clearest new safety capability. Items 10-13 should be budgeted as focused extensions, not sold as independent routing breakthroughs. None has a supported numerical completion-rate benefit for the supplied corpus.

### Ideas to reject or defer

- **Reject a single voltage-to-spacing formula.** It loses waveform, environment, insulation purpose, product-standard and construction information. [9][11]
- **Reject automatic credit for every slot.** Width qualification and endpoint paths matter. [19]
- **Reject a solder-mask/coating checkbox that reduces distances.** Qualification is part of the construction. [16]
- **Reject universal amperes-per-via and width-only 300 A approval.** Measured via behavior depends on connected copper and conditions. [4]
- **Reject unrestricted automatic barrier inference.** The reviewed evidence does not establish a validated general algorithm; retain explicit annotations and unresolved states.
- **Reject blanket grounded shielding and maximum switching-node copper.** The Infineon counterexample and Wolfspeed guidance contradict those defaults. [6][7]
- **Defer a wholesale curved/any-angle router for this question.** The strongest evidence supports limited high-voltage shape auditing and surface-aware constraints, not a demonstrated need to replace the entire routing representation. [7]
- **Reject certification claims from DRC agreement, fillets, or a DC solver.** Each addresses only part of the applicable construction and operating problem.

### Explicit search gaps and unresolved evidence

The following were searched for but **not established sufficiently to support the requested exact claim**:

1. Complete numerical requirements from all listed current paid standards, including the new IEC 62109-1:2026 tables.
2. Current-edition, exact-table attribution for numerical groove width X, special groove exceptions, cemented-joint measurement and all coating/inner-layer cases. Consequently, no numerical X table is quoted.
3. A complete tagged-source comparison proving every slot, board-edge, NPTH and three-dimensional creepage behavior in KiCad 9, 10 and 11; the rolling source is identified separately.
4. A documented KiCad net-class operating-voltage field that automatically determines creepage, and a fully established interactive-router creepage enforcement contract.
5. The current resolution status of KiCad issue 24523; it is reported as a specific observed development-build defect, not asserted to remain open.
6. Exact HyperLynx Safety creepage semantics, and complete public algorithm/slot-width specifications for Allegro, Xpedition and Zuken.
7. A published, validated, non-LLM method that automatically infers complete PCB insulation barriers from arbitrary schematics/netlists, including isolators, transformers, Y capacitors and isolated converters.
8. Quantified gains from automatic creepage-aware routing or automatic slot synthesis applicable to this engine's boards.
9. Qualifying measured high-current via-array and thermal-via-array datasets spanning the requested constructions, or evidence supporting a universal 10-300 A rating method.
10. Manufacturer-independent heavy-copper etch/spacing values, solder-reinforcement credit, terminal/busbar qualification or verified Onderdonk/Preece short-circuit predictions for the requested boards.
11. Dated, fully examined application notes from all ten requested vendors. Infineon, Wolfspeed and TI support the technical discussion; the other vendor leads are not treated as completed evidence.
12. Fully verified public corpus entries with all requested licence, KiCad version, layer, voltage and custom-creepage-rule fields. Candidate URLs are supplied, but no missing metadata are invented.

These gaps limit the report's numerical compliance coverage, not the architectural conclusion: implement explicit insulation contracts and independent surface geometry first, connect them to the existing router and solvers, and reserve approval for constructions whose inputs and evidence are actually known.

## References

### Standards and free technical explanations

- IEC, **IEC 60664-1:2020+AMD1:2025 CSV**, edition 3.1, published 6 May 2025: https://webstore.iec.ch/en/publication/107319
- IEC, **IEC 62368-1:2023**, edition 4.0, published 26 May 2023: https://webstore.iec.ch/en/publication/69308
- IEC, **IEC 61010-1:2010+AMD1:2016**, edition 3.1, consolidated publication 10 January 2017: https://webstore.iec.ch/en/publication/59769
- IEC, **IEC 60601-1 consolidated edition 3.2**, published 20 August 2020: https://webstore.iec.ch/en/publication/67497
- ANSI/UL, **UL 840 edition 3-2005 (2026)**, reaffirmed 7 July 2026: https://webstore.ansi.org/standards/ul/ul840ed20052026
- IEC, **IEC 61800-5-1:2022**, edition 3, published 31 August 2022: https://webstore.iec.ch/en/publication/62103
- IEC, **IEC 62109-1:2026**, edition 2, published 27 November 2026: https://webstore.iec.ch/en/publication/86154
- IEC, **IEC 60664-3:2016**, edition 3, published 4 November 2016: https://webstore.iec.ch/en/publication/26148
- IPC, **IPC-2221C contents**, December 2023: https://www.electronics.org/TOC/IPC-2221C-TOC.pdf
- IPC, **Document Revision Table**, revision/status reference: https://www.ipc.org/ipc-document-revision-table
- TI, Wei Zhang and Thomas LaBella, **Demystifying Clearance and Creepage Distance for High-Voltage End Equipment**, SLUP419, March 2024: https://www.ti.com/lit/ml/slup419/slup419.pdf
- Bourns, **Creepage and Clearance in Transformers: Practical Guidance from IEC 60664-1 and IEC 61558-1**, date not established: https://bourns.com/docs/technical-documents/technical-library/inductive-components/publications/bourns_creepage_clearance_transformers-standards_practical_guidance_white_paper.pdf

### KiCad and other checker documentation

- KiCad, **9.0.0 release**, 20 February 2025: https://www.kicad.org/blog/2025/02/Version-9.0.0-Released
- KiCad, **9.0 PCB Editor manual**: https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
- KiCad, **10.0.0 release**, 20 March 2026: https://www.kicad.org/blog/2026/03/Version-10.0.0-Released
- KiCad, **10.0 PCB Editor manual**: https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
- KiCad, **11.0.0 RC1 announcement**, 16 December 2026: https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available/
- KiCad, **rolling creepage-provider source documentation**, not a release-pinned reference: https://docs.kicad.org/doxygen/drc__provider__creepage_8cpp_source.html
- KiCad, **rolling creepage-engine source documentation**: https://docs.kicad.org/doxygen/drc__creepage__engine_8cpp_source.html
- KiCad, **rolling NETCLASS documentation**: https://docs.kicad.org/doxygen/classNETCLASS.html
- KiCad, **issue 24523**, complex NPTH slot-path report; resolution status not established: https://gitlab.com/kicad/code/kicad/-/work_items/24523
- Altium, **Electrical Design Rules**, updated 26 November 2026: https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/electrical
- EMA/Cadence workflow, **How to Analyze Creepage and Clearance in a PCB Design**, updated 8 August 2024: https://www.ema-eda.com/how-to-page/how-to-analyze-creepage-and-clearance-in-a-pcb-design
- Siemens, **PCB Creepage**, 7 May 2021: https://blogs.sw.siemens.com/xcelerator-academy/2021/05/07/pcb-creepage
- Siemens, **Improving Functional Safety Analysis**, 1 April 2026; not a detailed creepage specification: https://blogs.sw.siemens.com/electronic-systems-design/2026/04/01/improving-functional-safety-analysis
- Zuken, **Creepage Checking According to IPC Standards**, date not established: https://www.zuken.com/en/resource/creepage-checking-according-to-ipc-standards
- **Creepage-Checker**, open-source repository: https://github.com/florinadrian-moraru/Creepage-Checker

### Current and wide-bandgap evidence

- Douglas Brooks and Johannes Adam, **Vias Are Cooler Than We Think**, 26 November 2019: https://www.signalintegrityjournal.com/articles/1459-vias-are-cooler-than-we-think
- Wolfspeed, **PCB Layout Techniques for Discrete SiC MOSFETs**, PRD-06752 rev01, September 2024: https://assets.wolfspeed.com/uploads/2024/10/Wolfspeed_PRD-06752_PCB_Layout_Techniques_for_Discrete_SiC_MOSFETs_Application_Note.pdf
- Infineon, **CoolGaN High-Voltage Power Transistors for PCB Layout Optimization**, AN151809 v2.0, 11 September 2025: https://www.infineon.com/assets/row/public/documents/24/42/infineon-coolgan-high-voltage-power-transistors-for-pcb-layout-optimization-applicationnotes-en.pdf

### Discovery-only leads, not technical evidence used for conclusions

- ADI AN-0971: https://www.analog.com/en/app-notes/an-0971.html
- ADI AN-1109: https://www.analog.com/media/en/technical-documentation/application-notes/AN-1109.pdf
- onsemi AND9949: https://www.onsemi.com/download/application-notes/pdf/and9949-d.pdf
- onsemi TND6415: https://www.onsemi.com/pub/collateral/tnd6415-d.pdf
- ST STGAP2S datasheet: https://www.st.com/resource/en/datasheet/stgap2s.pdf
- GaN Systems GN005: https://gansystems.com/wp-content/uploads/2018/01/GN005_PCB-Thermal-Design-Guide-Enhancement-Mode-031815.pdf
- EPC layout presentation lead: https://epc-co.com/epc/Portals/0/epc/documents/presentations/pcb-layout-rules-04292025.pdf
- Navitas AN010 lead: https://navitassemi.com/download/thermal-management-of-ganfast-power-ics?ind=1612181545955&wpdmdl=36588
- Power Integrations design support: https://www.power.com/design-support

## References

1. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
2. *Drc Provider Creepage 8Cpp Source*. https://docs.kicad.org/doxygen/drc__provider__creepage_8cpp_source.html
3. *Version 10.0.0 Released*. https://www.kicad.org/blog/2026/03/Version-10.0.0-Released
4. *Vias Are Cooler Than We Think | 2019-11-06 | Signal Integrity Journal*. https://www.signalintegrityjournal.com/articles/1459-vias-are-cooler-than-we-think
5. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
6. *Optimizing PCB layout for CoolGaN™ power transistors in SMPS applications*. https://www.infineon.com/assets/row/public/documents/24/42/infineon-coolgan-high-voltage-power-transistors-for-pcb-layout-optimization-applicationnotes-en.pdf
7. *PRD-06752: Discrete SiC MOSFETs PCB Layout Techniques | Wolfspeed*. https://assets.wolfspeed.com/uploads/2024/10/Wolfspeed_PRD-06752_PCB_Layout_Techniques_for_Discrete_SiC_MOSFETs_Application_Note.pdf
8. *IEC 60664-1:2020+AMD1:2025 CSV | IEC*. https://webstore.iec.ch/en/publication/107319
9. *Demystifying Clearance and Creepage Distance for High-Voltage End Equipment*. https://www.ti.com/lit/ml/slup419/slup419.pdf?ts=1796825897546
10. *IEC 61010-1:2010+AMD1:2016 CSV | IEC*. https://webstore.iec.ch/en/publication/59769
11. *Most recent*. https://webstore.ansi.org/standards/ul/ul840ed20052026
12. *IEC 60601-1:2005+AMD1:2012+AMD2:2020 CSV | IEC*. https://webstore.iec.ch/en/publication/67497
13. *IPC=2221C-table of contents*. https://www.electronics.org/TOC/IPC-2221C-TOC.pdf
14. *IEC 62368-1:2023 | IEC*. https://webstore.iec.ch/en/publication/69308
15. *IPC Standards Revision Table | electronics.org*. https://www.ipc.org/ipc-document-revision-table
16. *IEC 60664-3:2016 | IEC*. https://webstore.iec.ch/en/publication/26148
17. *IEC 61800-5-1:2022 | IEC*. https://webstore.iec.ch/en/publication/62103
18. *IEC 62109-1:2026 | IEC*. https://webstore.iec.ch/en/publication/86154
19. *Creepage and Clearance in Transformers:*. https://bourns.com/docs/technical-documents/technical-library/inductive-components/publications/bourns_creepage_clearance_transformers-standards_practical_guidance_white_paper.pdf
20. *Creepage DRC calculation fails for more complex paths around NPTH slots (#24523) · Issues · KiCad / KiCad Source Code / kicad · GitLab*. https://gitlab.com/kicad/code/kicad/-/work_items/24523
21. *Improving functional safety analysis - Electronic Systems Design*. https://blogs.sw.siemens.com/electronic-systems-design/2026/04/01/improving-functional-safety-analysis
22. *KiCad Version 11.0.0 Release Candidate 1 Available*. https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available/
23. *Version 9.0.0 Released | KiCad*. https://www.kicad.org/blog/2025/02/Version-9.0.0-Released
24. *Detailed Description*. https://docs.kicad.org/doxygen/classNETCLASS.html
25. *PCB Creepage Checking According to IPC Standards - Zuken EN*. https://www.zuken.com/en/resource/creepage-checking-according-to-ipc-standards
26. *PCB Creepage - Siemens Xcelerator Academy*. https://blogs.sw.siemens.com/xcelerator-academy/2021/05/07/pcb-creepage
27. *Drc Creepage Engine 8Cpp Source*. https://docs.kicad.org/doxygen/drc__creepage__engine_8cpp_source.html
28. *Electrical Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/design-rule-types/electrical
29. *How to Analyze Creepage and Clearance in a PCB Design | EMA Design Automation*. https://www.ema-eda.com/how-to-page/how-to-analyze-creepage-and-clearance-in-a-pcb-design
30. *GitHub - florinadrian-moraru/Creepage-Checker: A KiCAD plugin to check creepage distances · GitHub*. https://github.com/florinadrian-moraru/Creepage-Checker
