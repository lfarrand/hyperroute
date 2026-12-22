# Safer Pin Reassignment for Deterministic PCB Routing

## Executive Summary

- **Build On KiCad 10, Not An Assumed Missing Feature**: KiCad **10.0, released March 20, 2026**, adds unconstrained pin and gate swaps with forward and back annotation. The missing capability for your engine is safe, automatic selection of legal permutations, not another manual swap command. [6]
- **Keep Permission Separate From Optimization**: KiCad 10 does not establish functional equivalence before swapping pins or units. Your engine must supply the eligibility rules, electrical restrictions and change record independently. [11]
- **Optimize Assignment And Escape Together**: Lei and Mak's **FPL 2011** paper reports an average **54.5% wirelength improvement** over a two-stage assignment-then-escape approach. This supports coupled optimization, but it is not a forecast of completion improvement on your boards. [7]
- **Do Not Optimize Crossings Alone**: In the DATE 2008 comparison, a zero-flyline-crossing assignment still has **+56% routed length and +16% vias** relative to the table's reference assignment. Crossing count should guide candidate generation, not determine acceptance. [50]
- **Distinguish Reassignment From Detour Routing**: The 2019 two-sided bus-untangling study tests **15 to 320 nets**, but untangles fixed net connections using detours. It is evidence for an ordering-aware routing extension, not evidence that those pins are interchangeable. [48]
- **Use Open Data Selectively**: STM32 open pin data is **BSD-3-Clause**; the X-Ray and Trellis databases are **CC0-1.0**. Vendor pinout downloads and an open-source tool's licence do not, by themselves, establish redistribution rights for every associated database. [16][1][51][56]
- **Treat KiCad 11 APIs As A Separate Target**: Official API documentation distinguishes PCB-only plugins in **KiCad 9 and 10** from schematic plugins in **KiCad 11**. Current API documentation must not be treated as proof that a KiCad 10 installation exposes schematic transactions. [28]
- **Make An ECO Part Of Every Accepted Swap**: Commercial workflows synchronize pin changes with the schematic or FPGA assignment files. Your acceptance unit should likewise be the board, schematic and affected firmware/FPGA maps together, followed by permutation-equivalence checks and your existing physical sign-off. [4][13][25]

**Recommendation:** implement a permission-controlled, permutation-aware optimization layer around the existing router. Start with small same-package digital groups and designer-controlled connector ordering. Pursue joint BGA assignment and escape only after that layer can round-trip a change through KiCad without losing logical identity.

The assessment below uses public evidence available for the **December 22, 2026** cutoff. Where documentation establishes only a feature's existence, or a dataset's licence but not its complete electrical constraints, that distinction is retained.

## 1. KiCad 9, 10 And 11: What Actually Changes

### Version-specific support

| Capability | KiCad 9 | KiCad 10 | KiCad 11 / development documentation at the cutoff |
|---|---|---|---|
| Connectivity-aware PCB pin swap | No documented equivalent of the new 10.0 PCB command was established. Do not confuse the generic position-swap command with net reassignment. | Exchanges nets among selected pads of the **same footprint**. No equivalence check. | The development schematic manual still describes unconstrained swaps; no constrained compatibility system was established. |
| Gate/unit swap | Manual symbol-unit changes and generic swapping exist; this is not evidence of a PCB-to-schematic gate-swap workflow. | Exchanges the connections of units belonging to the **same symbol**. PCB units must have the same pin count. | Development documentation continues to describe unconstrained unit swaps. |
| Alternate pin definition | Supported: the 9.0 release notes explicitly add indicators for pins with alternate definitions. | Alternate definitions select a combination of pin name, electrical type and graphic style. | No independently established new legal-assignment database or constrained swap-group model. |
| Board-to-schematic transfer of pin/gate swaps | The swap-transfer workflow introduced in 10.0 should not be assumed available. | Supported through **Update Schematic from PCB**, with swap transfer enabled. | Annotation operations appear in current API documentation, but version availability must be checked independently. |
| Functional/electrical swap permission | No verified general equivalent-pin schema found. | Explicitly the designer's responsibility. | A constrained system remains unestablished in the evidence reviewed. |
| IPC editor coverage | IPC introduced; PCB editor. | PCB editor. | Official documentation adds schematic-editor plugins; current Python documentation marks `get_schematic()` as added in 11. |

Sources: KiCad 9 manual and release notes; KiCad 10 manuals and release announcement; development manual; IPC documentation. [19][23][14][11][6][32][28][30]

The important boundary is **net reassignment versus symbol presentation**. Selecting an alternate pin name is not a proof that another physical package pin can implement the same peripheral function.

### KiCad 10's back-annotation choices matter

The PCB manual states that pad nets change immediately, while the schematic changes only after back annotation. The schematic can represent the change by modifying pins in its local symbol copy or by changing attached labels. [11] The schematic manual likewise distinguishes swapping labels from swapping pins while leaving the connected wiring in place. [14]

The implementation discussion in **merge request !2306, submitted September 10, 2025**, is useful architectural evidence. It says the PCB does not maintain a swap history: the schematic editor compares connectivity during back annotation. It also describes schematic-only symbol copies rather than changes to library symbols. [5]

That discussion contains unfinished checklist items, whereas the **March 20, 2026 release announcement and 10.0 manuals** document delivered functionality. The older checklist is therefore not evidence that the released feature is missing. Conversely, the release announcement's statement that constrained swapping may come later is not evidence that a constrained system subsequently shipped. [5][6]

**Case: a multi-unit buffer.** KiCad can structurally accept two equal-pin-count units even when their electrical roles are not equivalent. Your engine should first establish a complete channel mapping - input, output and any channel-specific controls - and only then ask KiCad to carry the approved connectivity change back to the schematic.

Preserve your own permutation ledger. Otherwise, a later connectivity comparison may recover the resulting mapping without preserving why the optimizer considered it legal, which policy authorized it, or which firmware changes accompanied it.

### File semantics and IPC limitations

The documented symbol and schematic formats apply from KiCad 6 onward. Schematic instances identify their library symbol and unit; symbol pins have names and numbers. The footprint fields `pinfunction` and `pintype` describe the associated schematic pin's name and electrical type. They are not documented electrical-interchangeability certificates. [20][26][22]

I did **not establish a documented, general pin-equivalence/swap-group field** in the retrieved KiCad symbol or footprint specifications. Unit organization, alternate definitions, matching names and equal pin counts must not be promoted into such a field. KiCad 10's explicit unconstrained behavior is the decisive evidence. [14][11]

For IPC integration:

- KiCad 9/10 plugins are PCB-side; schematic support is documented for 11. [28]
- Current Python API documentation describes forward/back annotation operations requiring both documents open in the same project. The forward operation supports a dry run; back annotation requires an update option. [30]
- I did **not verify a dedicated KiCad 10 IPC pin-swap/gate-swap command, swap-group query, or atomic board-plus-schematic ECO transaction**.
- Do not infer API availability from a PCB UI command. For KiCad 10, retain a staged-file and explicit native back-annotation path until the required pad/net mutations and round-trip behavior are verified against the supported API version.

**Decision:** target KiCad 10's native back-annotation semantics now, but keep the legality database and transaction record engine-owned. Treat KiCad 11 schematic automation as a separately versioned adapter.

## 2. Commercial Workflows And Exchange Formats

### What the established tools demonstrate

| Tool | Documented mechanism | Permission and change handling | Evidence/date |
|---|---|---|---|
| **Altium Designer** | Pin groups; differential-pair groups; sub-part groups and sequence IDs. Part swapping here concerns suitably constructed sub-parts, not unrestricted replacement of arbitrary components. | Empty pin-group values disable swapping. Changes return through Design Update; project options select symbol-pin changes or label changes. | Documentation updated **October 5, 2026**. [4] |
| **Altium FPGA Pin Mapper** | Imports Xilinx/Altera CSV assignments and Altium Pin Info data; displays bank, I/O and differential-pair groupings. | Can update schematic labels or the external CSV. Critical mismatches block updates. The documented beta does **not** automatically supply advanced swap groups; they remain manually defined. | Updated **October 5, 2026**. [13] |
| **Cadence Allegro / Design Entry CIS** | Pin, gate and package swapping; matching `PinGroup` values authorize pin swaps; `SWAP_INFO` controls split-part behavior. | Available destinations are highlighted; updated connectivity is back-annotated to the schematic. | Cadence technical article, **January 9, 2013**. [27] |
| **Cadence FPGA System Planner** | Joint FPGA/PCB pin assignment using placement and FPGA-specific rules. | Explicitly considers power/reference pins, dedicated I/O, configuration/JTAG, banks, clock regions, memory-strobe relationships and existing bank connections. Detailed exchange-file behavior was not established here. | Cadence article, **August 27, 2013**. [29] |
| **Siemens Xpedition / I/O optimizer** | Automatic assignment, interactive reassignment, signal-standard supervision and pin-specific constraints. | Synchronizes FPGA, schematic and layout information; the schematic user decides when updated FPGA information transfers to PCB design. | Public product documentation, undated. [25] |
| **Zuken CR-8000 Graphical Pin Manager** | Interactive swapping and automatic assignment optimization; imports FPGA-suite assignments, BSDL, HDL or CSV. | Reviews I/O constraints and exports a pin report to FPGA tools. Exact gate-swap permission and back-annotation details were not established from this page. | Public product documentation, undated. [24] |

The common architecture is not simply "swap nearby endpoints." It is **declared compatibility, constrained assignment, and synchronization of multiple design representations**.

**Case: Altium's FPGA mapper exposes a useful limitation.** Its grouping display can show banks and differential pairs, yet its documentation says advanced swap-group copying is planned rather than available. Linking a CSV can also make the Pin Group column read-only to prevent synchronization conflicts. [13]

That distinction is directly relevant to your importer: **knowing a pin's capabilities is not the same as possessing permission to move a particular signal there**. Store capability, project authorization and current assignment separately.

### EasyEDA and open-tool evidence is narrower

Public documentation leads were located for EasyEDA Pro's FPGA-pin-swap pages in both the PCB and schematic guides:

- `https://prodocs.easyeda.com/cn/pcb/tools-pin-swap`
- `http://prodocs.easyeda.com/cn/schematic/tools-pin-swap`

For open tools, relevant primary manuals were located at:

- pcb-rnd back annotation: `http://repo.hu/projects/pcb-rnd/user/06_feature/backann/index.html`
- Horizon EDA, Backannotating connections: `https://docs.horizon-eda.org/en/latest/backannotation.html`
- Lepton EDA, PADS PowerPCB back annotation: `https://lepton-eda.github.io/lepton-manual.html/Back-annotation-from-PADS-PowerPCB.html`

Their exact version-specific legality rules, gate semantics and complete round-trip behavior were **not established sufficiently to claim parity** with the verified workflows above. They are public documentation leads, not validated implementation dependencies.

### Which formats carry permission, and which carry only assignment?

| Format | Established semantics | Engine consequence |
|---|---|---|
| **Specctra DSN logical parts** | The **May 2000, version 10.0** language reference encodes gate/subgate identities and swap codes in logical-part pin records. Equal codes alone are insufficient across incompatible subgates. [31] | Import the hierarchy and correspondence, not just a flat integer group. |
| **Specctra SES `was_is`** | Records original-to-new pin references after swaps. It records the resulting mapping, not the complete swap history. [31] | Emit the final mapping and preserve a richer engine-side ECO ledger. |
| **KiCad native files** | Carry physical/logical assignments, symbol units and pin metadata. A general constrained swap-group schema was not established. [26][22] | Use a versioned sidecar permission model rather than overloading names or unrelated fields. |
| **IPC-2581C** | The retrieved schema did not establish an explicit swap-equivalence permission mechanism. [21] | Do not treat manufacturing connectivity as authorization to change circuit connectivity. |
| **Vendor pinout CSV/XLS files** | Describe package capabilities or assignments to varying degrees; Altium's mapper documentation explicitly distinguishes imported pin information from swap groups. [13] | Separate capability import from project-approved groups. |
| **XDC, QSF, LPF, device tree and pin-mux headers** | Treat these as assignment/configuration artifacts that must accompany an approved change, not as a universal interchangeable-pin declaration. | Write narrowly scoped, reviewable edits; reject constructs the adapter cannot preserve. |

**Decision:** DSN is a genuine source of structured swap information. SES is a mapping output. Neither Gerber geometry nor a manufacturing netlist should create new swap permissions.

## 3. MCU Pin Data: Useful Inputs, Not Complete Legality Models

The following table distinguishes verified licences from licence assumptions. "Not established" means that the retrieved evidence does not support using that property as an automatic legality rule.

| Source and URL | Licence | Format | Capabilities established | Important missing coverage |
|---|---|---|---|---|
| **STM32_open_pin_data** - `https://github.com/STMicroelectronics/STM32_open_pin_data` | **BSD-3-Clause**, copyright 2020 STMicroelectronics. [1] | XML MCU/configuration data; a published subset of the CubeMX database. [16] | Pin-configuration purpose, device/package and peripheral metadata. A sample H750 XML includes an explicit conflict between `FMC_NE2` and `FMC_NCE`. [2] | Do not assume complete bank-voltage, clock, differential or SSO legality from the top-level description. The relevant pin/IP XML must be qualified per device. |
| **NXP MCUXpresso example** - `https://github.com/nxp-mcuxpresso/legacy-mcux-sdk/blob/main/devices/MIMXRT1062/drivers/fsl_iomuxc.h` | File explicitly **BSD-3-Clause**. [58] | C macro tuples and configuration APIs. | Mux register, mux mode, input register, input daisy and configuration register; alternate GPIO, SEMC, PWM, SPI, XBAR and FLEXIO functions. [58] | Not a package-ball database or a complete bank-voltage, differential, clock or SSO constraint set. Qualification is device/file-specific. |
| **Microchip packs** - `https://packs.download.microchip.com/` | **Pack-specific**. Apache-2.0 is explicitly reported for particular ATtiny/PIC32 pack updates; not established for every pack. [39] | Device-family packs; PDSC metadata and ATDF device descriptions are referenced. [39] | Device metadata and selected peripheral-mux corrections are documented. | A fully qualified package-pin/alternate-function schema and redistribution licence were not established for a selected MCU pack. Do not apply a repository-wide licence assumption. |
| **RP2040/RP2350 Pico SDK** - `https://github.com/raspberrypi/pico-sdk` | **BSD-3-Clause** at repository level. [38] | C/C++ hardware APIs and register-definition headers. [38] | A useful implementation reference for RP-series hardware access. | SDK function enums alone are not a complete per-pin legal peripheral assignment matrix. |
| **RP2040/RP2350 rp-hal** - `https://github.com/rp-rs/rp-hal` | Repository contents **MIT OR Apache-2.0**. [41] | Rust type-level pin/function declarations. | RP2040 `ValidFunction` mappings include GPIO-specific function validity and a restricted clock-function set. [59] | Peripheral instance/signal selection, package bonding, voltage, ADC and board reservations need additional data. The RP2350 documentation establishes the `ValidFunction` concept, not a fully audited package matrix. [55] |
| **ESP32 ESP-IDF** - `https://github.com/espressif/esp-idf/blob/master/components/soc/esp32/include/soc/gpio_sig_map.h` | Header explicitly **Apache-2.0**, copyright 2015-2016. [61] | C signal-name/index definitions. | GPIO-matrix peripheral signal identifiers. [61] | This file is not a package-pin map or complete GPIO eligibility list. Pair it with chip-specific GPIO restrictions and package data. |
| **Nordic nrfx** - `https://github.com/nordicsemi/nrfx/blob/master/LICENSE` | Retrieved licence explicitly **BSD-3-Clause**. [33] | C HAL/device definitions; combine with pinctrl data below. | Licence suitability is established for the retrieved nrfx version. | No complete package-pin, bank-voltage, differential or SSO model was established from this licence or the retrieved binding. |
| **Nordic Zephyr pinctrl** - `https://docs.zephyrproject.org/latest/build/dts/api/bindings/pinctrl/nordic%2Cnrf-pinctrl.html` | Inspect the actual binding/header/DTS file's SPDX notice; a documentation page is not a data licence grant. | DTS properties and C macros such as `NRF_PSEL`; `psels` arrays. [36] | Function-to-port/pin assignments and explicit disconnection. | Does not establish that every physically bonded pin supports every function, or supply all analog, voltage, clock or SSO restrictions. |
| **Device-tree pinctrl generally** - `https://docs.zephyrproject.org/latest/hardware/pinctrl/index.html` | **Per-file qualification required**. | DTS/DTSI state descriptions, bindings and associated headers. | Pin-controller configuration, including function selection and properties such as pulls. [34] | A board's current assignment is not the complete set of alternative assignments. No blanket electrical-legality conclusion follows from a binding. |

The best initial ingestion candidates are STM32's explicitly published XML and narrowly selected, permissively licensed device headers. A small qualified database is safer than broad family coverage assembled from incomplete mappings.

### Case: RP2040 function validity is weaker than peripheral equivalence

The RP2040 HAL mapping marks GPIO0-29 valid for broad function classes including SPI, UART, I2C, PWM and PIO, while clock-function validity is restricted to GPIO20-25. That is useful machine-readable filtering, but it does not establish that an arbitrary SPI signal can move to an arbitrary pin carrying the SPI function class.

An assignment adapter must still resolve the peripheral instance and signal role, package pin, external circuitry and firmware initialization. The rp-hal project itself warns that it does not know how a particular board is wired. [41] Therefore, a valid alternate-function selection should create a **candidate**, not an immediately accepted net permutation.

### Case: ESP32 demonstrates why exclusions are first-class data

Espressif's GPIO documentation identifies reserved flash/PSRAM connections, strapping pins, input-only pins without software pulls, JTAG pins and flashing/debug UART pins. It also documents ADC2/Wi-Fi restrictions. [43]

These restrictions cannot be reconstructed from the signal-index header alone. Use explicit package- and board-specific exclusions, and preserve reset/boot behavior as part of the contract. In particular, a firmware update cannot repair a strap decision already sampled before that firmware runs.

**Decision:** implement an auditable capability adapter with provenance down to the source file and device revision. Do not label any of these sources a complete electrical solver.

## 4. FPGA Pinouts And Open Databases

### Licence and constraint coverage

| Source and URL | Licence status | Format established | Banks / I/O voltage | Clock pins / differential pairs / SSO | Appropriate use |
|---|---|---|---|---|---|
| **AMD/Xilinx package files** - `https://www.amd.com/en/developer/resources/adaptive-socs-and-fpgas/package-pinout-files.html` | An open-data redistribution licence was **not established**. | Device-family package-file landing pages confirmed. [40] | Individual file schema and coverage not qualified here. | Individual file schema and SSO coverage not qualified here. | User-supplied import after a selected family/file is qualified; not a bundled open database by assumption. |
| **Intel/Altera pinouts** - `https://www.altera.com/design/devices/resources/pinouts` | Open redistribution terms not established. | Official **XLS/XLSX and PDF** pinout resources. [35] | Exact spreadsheet fields need qualification. | Do not assume package listings encode complete clock, pair and SSO legality. | Read-only package-capability import, subject to file terms. |
| **Lattice ECP5 resources** - `https://www.latticesemi.com/products/fpgaandcpld/ecp5?ActiveTab=BSDL+Model` | A reusable machine-data licence was not established. | Official resource lead located; individual machine-readable pinout not qualified. | Not established. | Not established. | Prefer a qualified open-data source where coverage is sufficient. |
| **Gowin GW1N guide** - `https://cdn.gowinsemi.com.cn/UG103E.pdf` | Copyright restrictions; reproduction/transmission requires prior written consent. [42] | PDF, **UG103-2.9.7E, September 22, 2026**. [42] | I/O banks and power/ground/NC pin classes. [42] | Package-level single-ended/differential counts are described; complete machine-readable legality and SSO constraints not established. [42] | Electrical reference, not a freely redistributable machine database. |
| **Project X-Ray database** - `https://github.com/f4pga/prjxray-db` | **CC0-1.0** database. [51] | `package_pins.csv`, one package pin per row. [53] | Explicit `bank`; no voltage-limit field established in this schema. [53] | `pin_function`, site and tile metadata; no complete differential/clock/SSO permission model established. [53] | Strong starting point for selected 7-series package identity and bank data. |
| **Trellis database** - `https://github.com/YosysHQ/prjtrellis-db` | **CC0-1.0** database; Trellis code separately states **ISC**. [56][57] | Device-family data and `devices.json` confirmed. [56] | Package/bank schema was not qualified in this review. | Complete clock, pair, voltage and SSO rules not established. | Qualify selected ECP5 package metadata before enabling assignment. |
| **Apicula** - `https://github.com/yosyshq/apicula` | Project **MIT**; a separate derived-database grant was not established. [54] | Public project and documentation; vendor-data descriptions include unstable `.dat` information. [60] | Documentation describes partially understood pin/bank information. [60] | No complete clock/differential/SSO model established here. | Do not ingest undocumented vendor structures as trusted permission data. |
| **nextpnr** - `https://github.com/YosysHQ/nextpnr` | Software **ISC**. [52] | Backend-specific chip databases; no universal package schema qualified here. | Backend and database provenance must be checked separately. | No universal legality coverage established. | An optional source of qualified open backend data, not a mandatory FPGA implementation dependency. |

The attractive starting point is **open, package-specific identity and bank data**, followed by explicit project policies. None of the verified sources establishes a universal FPGA pin-assignment validator.

### Case: X-Ray provides useful package facts, not a bank sign-off

The documented X-Ray CSV fields are `pin`, `bank`, `site`, `tile` and `pin_function`. [53] That is enough to connect physical package pins to FPGA resources and organize candidate domains by bank.

It is not enough to certify a proposed combination of I/O standards, bank supplies, reference requirements, clocking and simultaneous switching. Those are collective constraints: individually suitable pins can still form an unsuitable bank assignment. Use the CSV to constrain search, then require a separately sourced electrical policy.

Cadence's public FPGA-planning description reinforces this distinction. It lists configuration/JTAG, multi-use versus dedicated pins, clock regions, bank requirements and memory-strobe relationships as relevant assignment constraints. [29] A local open engine should model those categories explicitly rather than trying to infer them from package pin names.

**Decision:** start with a small open-FPGA/package whitelist. Emit constraints for review, but do not make proprietary vendor software a required dependency or claim complete vendor-equivalent legality checking.

## 5. Algorithms: Strong Evidence And Important Non-Equivalences

### What the literature actually measures

| Work | Venue/year and formulation | Constraints / problem size | Reported outcome | Transfer limit |
|---|---|---|---|---|
| **Meister, Lienig, Thomke, Novel Pin Assignment Algorithms for Components with Very High Pin Counts** | **DATE 2008**, pp. 837-842. Pin-assignment heuristics evaluated using geometric and routed metrics. [50][18] | MCM1 evaluation; considered nets are two-terminal. Its abstract model requires exactly one endpoint per selected location and gives nets no pin-location preferences or refusals. [50] | Table reference has **18,272 flyline crossings**. Several variants reach zero; their actual routed length/via outcomes differ substantially. [50] | Not a proof of legal MCU/FPGA reassignment. Complete board/pin counts were not established from the retrieved table evidence. |
| **Lei and Mak, Simultaneous Constrained Pin Assignment and Escape Routing for FPGA-PCB Codesign** | **FPL 2011**, pp. 435-440. Joint **ILP**, exploiting underlying network structure. [7] | FPGA assignment plus PCB escape. Detailed benchmark counts and full electrical constraint list unavailable in the accessible abstract. | Average **54.5% wirelength improvement** over the common two-stage approach. [7] | Author-reported research result, not KiCad completion data. |
| **Lei and Mak, extension considering differential pairs** | **IEEE TCAD 32(12), December 2013**, pp. 1866-1878. Joint ILP for differential and single-ended escape wirelength. [46] | Differential pairs plus single-ended signals. | Reports reductions in layers and/or wirelength, but no numerical magnitude established from the accessible abstract. [46] | Do not invent a gain or reuse the 2011 percentage as the extension's result. |
| **Luo et al., A New Strategy for Simultaneous Escape Based on Boundary Routing** | **IEEE TCAD 30(2), February 2011**, pp. 205-214. Boundary-routing strategy. [45] | Industrial simultaneous-escape cases; exact counts not established. | Solves all tested industrial problems; the source says Allegro completes half. [45] | Escape-routing comparison, not proof that changing pin assignment caused the improvement. |
| **Yan and Wong, Untangling twisted nets for bus routing** | **ICCAD 2007**. Optimal single-detour routing scheme to rematch boundary ordering. [47] | Twisted bus routing. | Abstract says previously unsolvable problems become solvable; numerical gains and board sizes not established. [47] | Boundary-order changes through routing must not be misreported as permission to reassign physical pins. |
| **Jin-Tai Yan, Two-sided Net Untangling with Internal Detours for Single-layer Bus Routing** | **ACM TODAES 24(6), Article 68, October 2019**. Capacity-aware detours, iterative rip-up/reassign; final algorithm **O(n^2)**; also compares with an ILP formulation. [48] | Six practical examples, **15-154 nets**; six random examples, **120-320 nets**. [48] | Average routability improvement **2.8%** over the compared two-sided algorithm; **18.7%, 18.7%, 3.5%** over three one-sided algorithms. Internal detours reduced **86.4%** against the specified one-sided comparison. [48] | Fixed net connections, specialized single-layer bus geometry; not arbitrary-board completion. |
| **Bayless, Hoos, Hu, Scalable, high-quality, SAT-based multi-layer escape routing** | **ICCAD 2016**. Symbolic graph/maximum-flow constraints using MonoSAT; jointly places traces and vias. [17] | Fixed pinout. Examples include a **28x28** array with **382 signal pins** and a **54x54** FPGA array with **1,755 signal pins**; supports several via technologies and differential pairs. [17] | Saves one or more layers against the compared greedy layer-by-layer method and can prove infeasibility at lower layer counts. [17] | Rectangular-array assumptions and separately handled power/ground limit direct transfer. It is not a pin-swap benchmark. [17] |

The evidence favors **joint feasibility and assignment**, but it does not provide a defensible percentage reduction in your 748 dense-board opens. No paper above measures your engine, your rule set or your benchmark corpus.

### Case: zero crossings can still produce worse routing

DATE 2008 provides the clearest warning against promoting your existing crossing count into the objective. Relative to its reference assignment, one zero-crossing variant has **+56% routed length and +16% vias**. Another zero-crossing variant has **-3.8% routed length and -4.2% vias**. [50]

The mechanism is that flylines do not represent physical channel capacity, escape obstacles or detailed route geometry. A visually planar assignment can force longer or less accessible routes. Your optimizer should therefore propose swaps using crossing/order information, run bounded routing, and accept only according to completed connections and checked physical cost.

### Matching is useful, but crossing cost is not simply additive

A proposed local formulation is a bipartite assignment between movable logical endpoints and legal physical pins. Binary assignment variables enforce one selected pin per endpoint and at most one endpoint per pin. Illegal edges are absent rather than merely expensive.

For additive costs - estimated path length, access difficulty, bank preference and reserved capacity - deterministic minimum-cost matching or min-cost flow is a natural first implementation. However, a crossing depends on **two assignments together**. Exact crossing minimization requires pairwise terms, an ordering formulation, or a bounded search around the additive solution; ordinary linear matching does not automatically solve it.

For a simple two-boundary bus channel, inversion count is a useful ordering signal. For a BGA, the relevant order is the order of **feasible escape exits**, not merely the order of pad coordinates. This is why the coupled-assignment literature is more relevant than nearest-pin matching alone. [7]

### Case: SAT escape is relevant, but not a new standalone recommendation

The ICCAD 2016 formulation models via occlusion rather than assuming that plain network flow captures every geometric interaction. [17] Its result supports using a stronger feasibility oracle for dense escapes.

You already plan SAT-based window repair. Adding permitted assignment variables to that repair is a useful extension, but should **not** be counted as an entirely new SAT capability. The new contribution is the legal endpoint permutation and its ECO, not the presence of another solver.

**Decision:** begin with deterministic matching plus bounded route-and-evaluate search. Reserve joint ILP/SAT-style assignment and escape for small, policy-qualified windows where the simpler model demonstrably fails.

## 6. Safety: A Swap Must Preserve More Than Connectivity

There is no universal rule that "GPIOs," "DDR bits," "op-amp units" or "LED channels" are interchangeable. The permission object must describe the complete transformation and its operating assumptions.

### Required safety policies

The following are recommended **fail-closed engine rules**, not claims that every named device family supports each transformation.

| Category | Permission required | Default rejection condition |
|---|---|---|
| **DDR data bits** | Exact memory-controller, memory-device and operating-mode authorization; declared bit group; handling of training, ECC and data-mask/inversion relationships. | Cross-byte or cross-nibble movement without explicit authorization; unsupported controller remapping. |
| **DDR byte lanes** | Whole-lane mapping including the associated strobe and applicable mask/control signals; controller-specific lane rules. | Moving DQ alone while leaving its required associated signals behind. |
| **DDR address/command/clock** | Explicit device/controller documentation and any required configuration transformation. | Treating address, command, clock, reset or chip-select signals as ordinary data bits. |
| **Differential pair exchange** | Exchange the complete pair as a bundle, with matching electrical role and project permission. | Splitting a pair or exchanging unlike interfaces. |
| **Differential polarity reversal** | A documented PHY/SerDes or receiver/transmitter inversion capability, including the exact configuration change and direction. | Assuming that differential signaling implies polarity tolerance. No device-specific polarity whitelist was qualified here. |
| **Analog/ADC channels** | Equivalent analog path, input range, reference, sampling behavior, calibration and firmware channel mapping. | Different gain/filter/protection networks, dedicated reference inputs or unmodeled calibration. |
| **Timers/PWM** | Matching timer instance/channel, complementary-output, dead-time, trigger and synchronization requirements. | Accepting a pin merely because its alternate-function list contains a timer name. |
| **Pull-ups, straps and boot pins** | Reset-state and boot-sampling equivalence, including external resistance and power sequencing. | Relying on application firmware to correct a pre-boot electrical difference. |
| **Debug/configuration pins** | Explicit policy for SWD/JTAG/programming/recovery and FPGA configuration roles. | Removing recovery access or consuming dedicated configuration pins unintentionally. |
| **Shared power/ground pins** | Normally fixed. Same-net copper routing may change under existing physical rules, but that is not permission to reassign power functions. | Treating identical pin names as evidence that supply domains, current paths or decoupling roles are interchangeable. |
| **Resistor arrays and buffers** | Complete isolated-channel mapping; preserve common pins, input-output correspondence, enables, direction and supply domains. | Swapping only one side of a channel, or confusing an isolated array with a commoned network. |
| **Level shifters** | Preserve A/B sides, direction, enable, rail domains and any channel-specific characteristics. | Same package or nominal channel count alone. |
| **LED channels/matrices** | Preserve current-setting and polarity constraints; update the coordinate/channel map. | Assuming a different displayed image is behaviorally equivalent. |
| **Connectors** | Designer control over both sides of the interface, cable and documentation, or an explicit external remapping agreement. | Repinning a standardized or externally fixed interface. |

Public FPGA-planning documentation explicitly recognizes many of these constraint categories, including banks, dedicated pins, configuration/JTAG and memory-strobe relationships. [29] Espressif's documented strap, debug, input-only and ADC exclusions show why the analogous MCU restrictions cannot be omitted. [43]

For memory, the public Altera Agilex 5 guide identifies pin swapping as conditional, and AMD provides a dedicated Versal DDR4 pin-rules section. These are **family/controller-specific rule sources**, not support for a generic DDR allow-list. [3][10] A complete executable DDR policy was not established in this review.

### Case: a programmable LED panel is not behaviorally symmetric by default

Antmicro's panel is a **10x14 matrix**, controllable by an RP2040 or iCE40 FPGA, with an external trigger. [8] Row/column or channel reassignment is a plausible routing opportunity, but the visible coordinate map is part of its behavior.

A safe transformation must update that map and preserve trigger and other fixed interface semantics. Without those updates, the board can pass DRC and still display the wrong image. This is a good early test case precisely because the intended behavior can be expressed as a small, reviewable permutation rather than assumed from the schematic's repeated structure.

### What can actually be proved

For explicitly approved groups, use **equivalence under a declared permutation**, not an unrestricted search for a vaguely similar circuit:

1. Build a typed logical connectivity graph, including device identity, parameters, channel roles, fixed interfaces and configuration artifacts.
2. Validate the proposed permutation against the policy. Complete gate/channel transformations must preserve every required terminal correspondence.
3. Apply that permutation to the reference graph and compare canonical connectivity with the proposed result.
4. Keep external identities fixed unless the policy explicitly includes their remapping.
5. Separately verify the emitted FPGA/firmware mapping against the same permutation.

Because the permutation is supplied, the checker can compare canonical endpoint multisets directly; it need not solve unconstrained graph isomorphism. This proves conformance to the **declared model**, not undocumented analog equivalence or arbitrary firmware behavior.

I did not establish a ready-made KiCad checker that provides this complete proof. It is a recommended engine feature, and its trusted boundary should be deliberately small.

**Decision:** permit less, prove more. A group should remain locked until its full electrical and configuration transformation is representable.

## 7. ECO And Determinism: Make The Change Reviewable And Reversible

### One permutation, several synchronized artifacts

Altium documents both schematic label updates and rewriting an external FPGA CSV; its multi-part FPGA guidance warns that moving pins among symbol parts can make symbols logically incorrect. [13][4] KiCad likewise offers pin-symbol versus label-based back annotation. [11]

Your engine should therefore distinguish a **physical package pin**, **logical signal**, **symbol pin representation**, and **firmware/HDL role**. A swap must not silently rename all four as if they were the same identifier.

| ECO artifact | Recommended contents | Acceptance check |
|---|---|---|
| Permission manifest | Group identity, eligible members, complete channel correspondence, fixed members, electrical assumptions and approval provenance. | Every changed assignment is authorized. |
| Assignment ledger | Stable component/pin IDs, old net, new net, logical role and selected permutation. | Bijection within the declared domain; no undeclared endpoint changes. |
| KiCad schematic update | Native back-annotation actions, affected symbols/labels and any local symbol-copy changes. | Forward-update the accepted schematic into a clean board copy and recover the intended connectivity. |
| FPGA constraints | Narrow changes to XDC, QSF, LPF or other supported assignment artifacts; retain unrelated constraints. | Parsed assignments match the ledger; unsupported constructs block commit. |
| Firmware map | Device-tree pinctrl changes, pin-mux headers, board definitions and channel/coordinate maps. | Every reassigned software-visible role has a corresponding accepted update. |
| Physical result | Changed copper and pads, route metrics and validation results. | Existing independent geometry and KiCad DRC checks find no new violations. |
| Review package | Human-readable before/after list, rationale, metric delta, policy version and inverse mapping. | Reviewer can approve or revert the entire change without reconstructing its intent. |

The table is a proposed transaction contract. It does not assume that KiCad 10's IPC interface provides a cross-editor atomic transaction.

### Case: native back annotation is necessary but not sufficient

The KiCad implementation discussion says the PCB editor does not track swap history and the schematic infers changes by comparing connectivity. [5] That is enough for a user-facing synchronization workflow, but it does not preserve the optimizer's complete authorization evidence.

Keep the sidecar ledger even when native back annotation succeeds. Stage all files against known input revisions, show the ECO, and commit the bundle only after all affected representations pass their checks. If a firmware or constraint adapter cannot represent a change, discard the board candidate rather than leaving a partially migrated project.

### Preserve your operation-count determinism

The following are implementation recommendations for your stated byte-identical requirement:

- Use integer geometry and costs, explicit overflow handling and canonical IDs.
- Specify deterministic tie-breaking for matching, min-cost flow, A* and swap enumeration.
- Budget candidate generation, relaxations and routing operations, not elapsed time.
- Give each portfolio branch its own fixed work allowance. Select from the same deterministic candidate set rather than accepting whichever thread finishes first.
- Normalize solver-produced assignments before serialization. A fixed random seed alone does not guarantee identical models or stopping behavior across parallel executions.
- Compare the **identity of violations**, not only the total DRC count. An unchanged error count can hide a newly introduced error elsewhere.
- Test the inverse permutation and the schematic-to-board round trip. Keep logical-equivalence failures separate from geometric failures.

Your existing DRC, fabrication, IPC-D-356 and assembly checks remain valuable, but they are existing sign-off infrastructure, not new pin-assignment capabilities. The new proof obligation is that the intended logical/configuration transformation and the realized copper agree.

**Decision:** make an incomplete ECO an invalid candidate, regardless of how many additional connections it routes.

## 8. Public KiCad Boards: Qualified Candidates And Unproven Groups

The repositories below establish useful public designs and licences. They do **not** publish an optimizer-ready authorization for every proposed group. The proposed groups are experiments requiring schematic and device-rule qualification, not claims that a safe swap has already been demonstrated.

| Board and URL | Licence | KiCad version established | Candidate groups | Locked/excluded roles and evidence limits |
|---|---|---|---|---|
| **Antmicro programmable LED panel** - `https://github.com/antmicro/programmable-led-panel` | **Apache-2.0**. [8] | README states **9.x**; native board and schematic files are listed. [8] | Qualified repeated LED-control channels; selected MCU/FPGA assignments; row/column mappings only with matching display-map changes. | External trigger, power, programming and unequal channels remain fixed. No measured routing gain or predeclared swap groups established. |
| **pico-ice** - `https://github.com/tinyvision-ai-inc/pico-ice` | **MIT**. [12] | Native KiCad design confirmed; exact saved version not established. [12] | Selected iCE40 user-I/O assignments, RP2040 peripheral candidates and designer-controlled interconnects. | Flash, clock, programming and externally fixed header roles require exclusions. It is a **four-layer** board, not a two-layer benchmark. [12] |
| **Antmicro LPDDR4 test board** - `https://github.com/antmicro/lpddr4-test-board` | **Apache-2.0**. [15] | README states **9.x**; native board file listed. [15] | Selected FPGA user-I/O or auxiliary mappings; memory data groups only after controller-specific authorization. | The design uses a Kintex-7 and a custom SO-DIMM interface. Do not assume memory or connector repinning is legal from the repository name. [15] |
| **Antmicro Kintex-410T development board** - `https://github.com/antmicro/kintex-410t-devboard` | **Apache-2.0**. [9] | Exact saved KiCad version not established in the retained evidence. | Candidate for a later FPGA pin-assignment study, after native files and legal bank/group domains are qualified. | No schematic-level safe group or measured gain established here. |

Use the LED panel first for small, observable permutations; pico-ice for mixed MCU/FPGA mapping; and the memory board as a restrictive later-stage test, including negative cases. None should be presented as an already proven two-layer pin-swap success.

### What a useful board experiment would establish

For each candidate, preserve the published design as a baseline and create an explicit experimental variant. Publish the exact revision, permission manifest, old/new assignments, firmware/constraint changes and routing-operation allowance. Do not compare a modified assignment against a different placement or rule set without identifying that additional change.

The cheapest positive test is not a whole-board reroute. Select one congested region containing a small legal group, exhaustively enumerate its permitted permutations, and route each under the same work allowance. This establishes whether the design actually contains useful assignment freedom before building a sophisticated optimizer.

Include negative controls: a fixed connector, a forbidden boot pin, an unequal analog channel, an incomplete buffer-channel swap, and a memory bit crossing a prohibited group boundary. They should be rejected before routing.

**Coverage limit:** I did not qualify a separate, clearly licensed native KiCad MCU-breakout or connector-adapter example with an exact saved KiCad version and a proven safe group. Public candidates were located, but they should not be promoted to qualified benchmarks without those facts.

**Decision:** the public-board deliverable should be a small set of audited permutation fixtures, not a long list of repositories whose repeated pins merely look swappable.

## 9. What Is Genuinely New, And What To Reject

### Nine new capabilities worth considering

The benefits below are **engineering expectations**, not measured performance claims.

**1. Typed swap contracts plus a permutation/ECO verifier.** This is the foundation: a machine-readable authorization describes complete pin, gate, channel and interface transformations. KiCad's unconstrained behavior makes it necessary, while commercial group/sequence models show the relevant separation of roles. [11][4] It has no direct routing gain, but prevents an optimizer from converting physical success into a functional failure.

**2. Legal-domain bus pin assignment.** Add actual assignment decisions to the existing crossing counter: deterministic matching for additive cost, followed by bounded permutation search and detailed routing. This is new because it changes endpoints; the existing crossing count only scores them. The DATE results justify route-based acceptance rather than crossing-only acceptance. [50]

**3. Joint BGA assignment and escape.** Let legal pin choices and escape exits be selected together, rather than assigning pins and then asking the existing escape planner to cope. This is the strongest directly relevant algorithmic direction in the literature, but also substantially more expensive than a local swap search. [7][46]

**4. Designer-controlled connector and boundary-order optimization.** Optimize legal endpoint order around connectors or escape boundaries, carrying any cable/mating-board map in the ECO. Keep this distinct from a general topological router. Fixed-pin detour literature motivates attention to ordering, but does not grant permission to change a connector's interface. [48]

**5. Complete gate/channel-bundle permutations.** Extend beyond the existing equal-two-pin-part swap to complete buffer channels, isolated resistor-array channels, level-shifter channels and similar structures. Use explicit terminal correspondences, common-control constraints and supply-domain checks. Altium's sub-part sequence IDs are a concrete commercial precedent. [4]

**6. MCU peripheral reassignment with generated pin maps.** Move a complete supported peripheral signal set within qualified pin domains, accounting for shared mux/daisy selections and firmware output. STM32 XML and the NXP mux tuples provide useful data sources, but neither removes the need for board reservations and functional policy. [16][2][58]

**7. Open-data FPGA bank/clock-aware assignment.** Begin with one supported package/backend and explicit project I/O standards and bank supplies. X-Ray's package/bank data is a practical seed; the broader constraint categories are documented by FPGA System Planner. [53][29] Do not claim vendor-equivalent legality for unsupported electrical rules.

**8. Differential-pair assignment as a bundle.** Permit complete pair-to-pair exchanges inside a declared pair group. This is separate from your planned coupled pair router, which routes a fixed assignment. Pair polarity remains locked unless separately authorized. Altium's pair-group mechanism and the 2013 joint-assignment paper support the distinction. [4][46]

**9. Controller-qualified memory-bit/lane transformations.** Implement only after one controller/memory combination has a fully sourced executable policy and all required mapping outputs. Treat this as a specialized transformation, not generic bit sorting. Memory-strobe and bank relationships already appear in documented commercial assignment constraints. [29]

### Small additions that should not be counted again

The following are useful supporting changes, not separate major capabilities:

- Emitting SES `was_is` from the accepted permutation. [31]
- Adding assignment variables to your planned SAT window repair.
- Reusing the existing crossing count, incremental rerouter, checkpoint system and portfolio framework.
- Reusing your existing DRC, geometry, fabrication and assembly checks after a logical change.
- Expanding the existing allow-list of equal two-pin parts, without introducing a new equivalence model.

### Ideas to reject or defer

Reject **unconstrained automatic KiCad swaps**, name-based equivalence, nearest-pad-only reassignment, and "same value means equivalent circuit role." Reject automatic connector repinning when the external interface is fixed. Reject blanket MCU GPIO, DDR-bit or differential-polarity permissions.

Defer a general detour/topological bus router as a solution to this question. The bus-untangling results are real, but a fixed-pin routing extension is a different capability from pin assignment, and its value should be benchmarked separately. [48]

Also reject mandatory proprietary-tool validation or vendor-database extraction as part of the engine's normal operation. Import a user-supplied, licensed assignment where appropriate, but keep the default workflow local and open. GPU acceleration and additional router variants are not substitutes for a legal assignment model and are already represented in your roadmap.

**Decision:** implement the authorization/ECO foundation and a small exact optimizer before investing in a broad FPGA or memory assignment system.

## 10. Synthesis: Rank By Recoverable Freedom, Not Pin Count

The strategies differ along three important dimensions:

| Strategy | Mechanism | Scope and likely leverage | Principal trade-off / evidence |
|---|---|---|---|
| **Small legal pin permutations** | Reassign a few endpoints, then reuse detailed routing. | Best early fit for congested two-layer buses and repeated digital channels. | Cheap enough for exhaustive truth sets; crossing reduction alone is unreliable. [50] |
| **Gate/channel bundles** | Preserve complete functional terminal correspondences. | Useful when repeated units create assignment freedom without changing peripheral configuration. | Shared controls, rails and unequal channels shrink the legal domain. Commercial sequence/group models provide a precedent. [4] |
| **MCU peripheral reassignment** | Change mux-capable pins and firmware configuration together. | Potentially useful on two-layer MCU-to-connector buses. | More configuration proof than a passive/gate swap; capability data is incomplete without board policy. [58][43] |
| **Joint FPGA/BGA assignment and escape** | Select package pins and feasible escape paths together. | Strongest direct research case for dense BGA escape. | Larger search and electrical-constraint burden; published wirelength gains are not whole-board completion guarantees. [7] |
| **Fixed-pin bus untangling** | Change route ordering through detours, not circuit assignment. | Helps when pins are locked but detour area exists. | Additional route length/capacity trade-offs; distinct from the requested swapping mechanism. [48] |

The non-obvious conclusion is that **more nominally interchangeable pins do not necessarily create more usable routing freedom**. The usable freedom is what remains after package bonding, banks, reset behavior, external interfaces, complete channel correspondences and configuration updates are fixed.

For your current failures, the first experiment should answer a narrow question: *does any legal permutation close an otherwise open connection under the same routing-operation allowance?* If the answer is no for a selected region, a better assignment optimizer is not the immediate remedy; the limiting factor may instead be pad access, geometry or routing capacity.

### Final ranked implementation table

All implementations below can be local C++20 with static, licensed data adapters. "High" and "medium" are conditional prioritization judgments, not benchmark results.

| Rank | New capability | Required data / mechanism | Expected benefit: two-layer buses / BGA escapes | Target fixtures | Cost | Main technical and licensing risks | Cheapest experiment and rejection condition |
|---:|---|---|---|---|---|---|---|
| **1** | **Swap contract + permutation/ECO verifier** | Explicit groups, terminal roles, stable IDs, inverse map and synchronized artifact checks. [11][4] | Enabler / enabler | Handcrafted gate/channel fixtures; LED panel | **Medium** | Under-modeled behavior; partial commits. Use an engine-owned schema, not inferred library permissions. | Exercise accepted and forbidden permutations plus inverse/round-trip tests. **Reject any transformation whose complete change cannot be represented and checked.** |
| **2** | **Legal-domain bus assignment** | Matching plus bounded search over approved endpoint domains; existing router supplies acceptance cost. [50] | High / medium | Small bus windows in the supplied corpus; qualified LED/MCU regions | **Medium** | Additive cost misses congestion; tie-breaking must be deterministic. No proprietary data needed for manually declared groups. | Exhaustively enumerate a small group. **Reject the heuristic if it misses an enumerated improving solution or changes undeclared connectivity; defer expansion if no legal candidate closes an open.** |
| **3** | **Joint BGA assignment and escape** | Legal pin domains, escape graph, capacity and via geometry; coupled optimization. [7] | Medium / high | Qualified FPGA regions; pico-ice or memory-board auxiliary I/O | **Large** | State-space growth; incomplete bank rules; solver/model determinism. Use permissive data and independently licensed solver components. | Compare sequential versus joint optimization on one small exhaustive escape fixture. **Reject expansion if joint search adds no feasible assignments within a fixed operation budget.** |
| **4** | **Connector/boundary-order optimization** | Movable interface positions, fixed anchors, mating/cable map and planar-order cost. [48] | High / medium | Designer-controlled adapter or connector fixture | **Medium** | External compatibility and documentation changes. No permission may be inferred from connector geometry. | Enumerate a small custom connector's legal orders. **Reject every candidate lacking a complete mating-interface ECO; defer if route completion never improves.** |
| **5** | **Gate/channel-bundle swaps** | Complete input/output/control correspondences, shared rails and parameters. [4] | High / medium | Buffer, isolated-array, LED-channel fixtures | **Medium** | Unequal channels, commoned resistor networks, OE/direction mistakes. Datasheet and symbol-data rights require qualification. | A repeated-channel fixture with deliberate unequal controls. **Reject if a partial-channel or unequal-channel swap is accepted.** |
| **6** | **MCU peripheral reassignment** | Qualified package/mux/daisy data, reservations and generated firmware map. [16][58] | High / medium | RP2040/STM32-style MCU regions after qualification | **Large** | Boot/debug/analog restrictions; incomplete database; per-file licences. | One peripheral on one MCU/package, with all legal choices hand-audited. **Reject if emitted initialization differs from the approved assignment or any reserved pin becomes eligible.** |
| **7** | **Open-data FPGA assignment** | Package/bank data plus explicit I/O, voltage, clock and fixed-function policy. [53][29] | Medium / high | One iCE40/ECP5/7-series package with qualified data | **Large** | Collective bank legality; database coverage and licence provenance. CC0 package data is useful but incomplete. | One bank with mixed legal/illegal assignments. **Reject unsupported standards or rules rather than silently accepting them; defer broad coverage without a complete local policy.** |
| **8** | **Differential bundle reassignment** | Pair-group permission, complete pair mapping, electrical-role compatibility; polarity locked. [4][46] | Medium / medium | Qualified pair-to-pair fixture | **Medium** | Accidental polarity reversal or unlike-interface exchange; existing pair routing is not permission. | Two equivalent pairs plus a prohibited polarity case. **Reject if a pair splits, polarity changes without permission, or no feasible-route improvement occurs.** |
| **9** | **Controller-qualified DDR transformations** | Exact bit/lane/strobe/mask policy plus controller and firmware/constraint mapping. [29][3][10] | Low-to-medium / potentially high | LPDDR4 test-board variant only after full qualification | **Large** | Training, ECC, masks, lane restrictions and controller-specific behavior; documentation/data rights. | One explicitly supported transformation and forbidden boundary cases. **Do not enable the feature until all policy and configuration outputs are checkable locally.** |

The first two ranks establish whether useful assignment freedom exists without committing to a broad device database. Ranks 3, 6, 7 and 9 should be gated by those results, not justified by the raw number of currently open connections.

### Explicitly searched for, but not established

- A shipped **KiCad 11 constrained swap-group system**, with an authoritative release/issue/MR trail establishing its exact schema and behavior.
- A documented **KiCad 10 IPC atomic pin/gate-swap plus schematic/firmware ECO transaction**, or a verified dedicated swap-group API.
- A general KiCad symbol/footprint equivalent-pin schema that can safely replace a project permission manifest.
- Confirmed IPC-2581C swap-equivalence permission semantics, rather than connectivity information.
- Exact, independently verified EasyEDA Pro, Horizon, pcb-rnd and Lepton feature parity for gate permissions and complete modern round trips.
- A single openly licensed MCU/FPGA database covering **package pins, alternate functions, bank voltages, clocking, differential restrictions and SSO limits** together.
- Qualified redistribution licences and complete machine schemas for all requested AMD, Altera, Lattice, Gowin, Microchip and device-tree sources.
- A controller-specific, executable DDR policy or a PHY/SerDes polarity whitelist suitable for immediate inclusion.
- A public, measured PCB-routing study establishing gains specifically from swapping equal passives, resistor-array channels, buffers, level shifters or LED channels under full behavioral-equivalence checks.
- A ready-made KiCad permutation-equivalence checker covering the schematic, FPGA constraints and firmware map together.
- Fully qualified MCU-breakout and connector-adapter benchmarks with an exact KiCad version, clear licence and proven safe groups.
- Any credible basis for predicting how many of your **30 demo opens or 748 dense-board opens** this work will close. Those counts are your supplied baseline, not a published pin-assignment benchmark.

## References

1. *STM32_open_pin_data/LICENSE at master · STMicroelectronics/STM32_open_pin_data · GitHub*. https://github.com/STMicroelectronics/STM32_open_pin_data/blob/master/LICENSE
2. *STM32_open_pin_data/mcu/STM32H750VBTx.xml at master · STMicroelectronics/STM32_open_pin_data · GitHub*. https://github.com/STMicroelectronics/STM32_open_pin_data/blob/master/mcu/STM32H750VBTx.xml
3. *8.2.3.7. Pin Swapping Guidelines - In Agilex® 5 devices, EMIF pin swapping is allowed under certain conditions. - 2026-10-28*. https://docs.altera.com/r/docs/817467/26.3/external-memory-interfaces-emif-ip-user-guide-agilex-5-fpgas-and-socs/pin-swapping-guidelines
4. *Swapping Pins, Pairs and Parts in a Design | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/sch-pcb/swapping-pins-pairs-parts
5. *Unconstrained Pin Net / Gate Net Swapping (!2306) · Merge requests · KiCad / KiCad Source Code / kicad · GitLab*. https://gitlab.com/kicad/code/kicad/-/merge_requests/2306
6. *Version 10.0.0 Released | KiCad*. https://kicad.org/blog/2026/03/Version-10.0.0-Released
7. *Simultaneous Constrained Pin Assignment and Escape Routing for FPGA-PCB Codesign*. https://www.computer.org/csdl/proceedings-article/fpl/2011/4529a435/12OmNzZmZqi
8. *GitHub - antmicro/programmable-led-panel: LED matrix controlled with iCE40 FPGA or RP2040 MCU for benchmarking and integration of video systems · GitHub*. https://github.com/antmicro/programmable-led-panel
9. *GitHub - antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard
10. *DDR4 Pin Rules - DDR4 Pin Rules - 1.1 English - PG313*. https://docs.amd.com/r/en-US/pg313-network-on-chip/DDR4-Pin-Rules
11. *Table of Contents*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
12. *GitHub - tinyvision-ai-inc/pico-ice: Raspberry Pi PICO board + Lattice iCE40 FPGA's · GitHub*. https://github.com/tinyvision-ai-inc/pico-ice
13. *Working with the FPGA Pin Mapper | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/sch-pcb/fpga-pin-mapper
14. *Table of Contents*. https://docs.kicad.org/10.0/en/eeschema/eeschema.html
15. *GitHub - antmicro/lpddr4-test-board: Experimental development board interfacing Xilinx Kintex-7 FPGA with LPDDR4 SDRAM · GitHub*. https://github.com/antmicro/lpddr4-test-board
16. *GitHub - STMicroelectronics/STM32_open_pin_data: This repo provides all the information required for the pin and board configuration of products based on STM32 MCU. · GitHub*. https://github.com/STMicroelectronics/STM32_open_pin_data
17. *ieeexplore.ieee.org*. https://ieeexplore.ieee.org/document/7827599
18. *jstage.jst.go.jp*. https://www.jstage.jst.go.jp/article/ipsjtsldm/5/0/5_0_14/_pdf
19. *Table of Contents*. https://docs.kicad.org/9.0/en/eeschema/eeschema.html
20. *Symbol Library File Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-symbol-lib
21. *KiCad/kicad-source-mirror/qa/data/pcbnew/ipc2581/IPC-2581C.xsd*. https://github.com/KiCad/kicad-source-mirror/blob/master/qa/data/pcbnew/ipc2581/IPC-2581C.xsd
22. *S-Expression Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-intro
23. *Version 9.0.0 Released | KiCad*. https://www.kicad.org/blog/2025/02/Version-9.0.0-Released
24. *FPGA/PCB Co-Design | Graphical Pin Manager | Zuken EN*. https://www.zuken.com/en/product/cr-8000/fpga-pin-optimization
25. *FPGA/PCB Co-Design | Siemens*. https://www.siemens.com/en-us/products/pcb/model-based-systems-engineering/fpga-pcb-codesign
26. *Schematic File Format | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/file-formats/sexpr-schematic
27. *Customer Support Recommended Pin Swapping In Allegro Design Entry Cis And Pcb Editor Flow*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/customer-support-recommended-pin-swapping-in-allegro-design-entry-cis-and-pcb-editor-flow
28. *For Add-on Developers | Developer Documentation | KiCad*. https://dev-docs.kicad.org/en/apis-and-binding/ipc-api/for-addon-developers/index.html
29. *Create Optimum Pin Assignments for FPGAs on PCBs - Part 1 of 2 - System, PCB, & Package Design - Cadence Blogs - Cadence Community*. https://community.cadence.com/cadence_blogs_8/b/pcb/posts/create-optimum-pin-assignments-for-fpgas-on-pcbs-part-1-of-2
30. *KiCad ¶*. https://docs.kicad.org/kicad-python/kicad.html
31. *SPECCTRA Design Language Reference*. https://cdn.hackaday.io/files/1666717130852064/specctra.pdf
32. *Schematic Editor | master | English | Documentation | KiCad*. https://docs.kicad.org/master/en/eeschema/eeschema.html
33. *nrfx/LICENSE at master · nordicsemi/nrfx · GitHub*. https://github.com/nordicsemi/nrfx/blob/master/LICENSE
34. *Pin Control — Zephyr Project Documentation*. https://docs.zephyrproject.org/latest/hardware/pinctrl/index.html
35. *Pin-Out Files for Altera® FPGAs | Altera*. https://www.altera.com/design/devices/resources/pinouts
36. *nordic,nrf-pinctrl — Zephyr Project Documentation*. https://docs.zephyrproject.org/latest/build/dts/api/bindings/pinctrl/nordic%2Cnrf-pinctrl.html
37. *espressif,esp32-pinctrl — Zephyr Project Documentation*. https://docs.zephyrproject.org/latest/build/dts/api/bindings/pinctrl/espressif%2Cesp32-pinctrl.html
38. *GitHub - raspberrypi/pico-sdk · GitHub*. https://github.com/raspberrypi/pico-sdk
39. *Microchip Packs Repository*. https://packs.download.microchip.com/
40. *Package Pinout Files*. https://www.amd.com/en/developer/resources/adaptive-socs-and-fpgas/package-pinout-files.html
41. *GitHub - rp-rs/rp-hal: A Rust Embedded-HAL for the rp series microcontrollers · GitHub*. https://github.com/rp-rs/rp-hal
42. *GW1N series of FPGA Products*. https://cdn.gowinsemi.com.cn/UG103E.pdf
43. *GPIO & RTC GPIO - ESP32 - — ESP-IDF Programming Guide v6.1.1 documentation*. https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/gpio.html
44. *Open-CMSIS-Packs | NXP Semiconductors*. https://www.nxp.com/design/design-center/software/development-software/mcuxpresso-software-and-tools-/open-cmsis-packs:OPEN-CMSIS-PACKS
45. *ieeexplore.ieee.org*. http://ieeexplore.ieee.org/document/5689348
46. *Simultaneous Constrained Pin Assignment and Escape Routing Considering Differential Pairs for FPGA-PCB Co-Design | IEEE Transactions on Computer-Aided Design of Integrated Circuits and Systems*. https://dl.acm.org/doi/abs/10.1109/TCAD.2013.2276536
47. *Untangling twisted nets for bus routing*. https://www.computer.org/csdl/proceedings-article/iccad/2007/04397297/12OmNqBbHVb
48. *Two-sided Net Untangling with Internal Detours for Single-layer Bus Routing*. https://dl.acm.org/doi/fullHtml/10.1145/3363184
49. *A dual model node based optimization algorithm for simultaneous escape routing in PCBs - PMC*. https://pmc.ncbi.nlm.nih.gov/articles/PMC8056246
50. *Novel Pin Assignment Algorithms for Components with Very High Pin Counts*. https://ifte.de/mitarbeiter/lienig/date2008pp837-842.pdf
51. *GitHub - f4pga/prjxray-db: Project X-Ray Database: XC7 Series · GitHub*. https://github.com/f4pga/prjxray-db
52. *GitHub - YosysHQ/nextpnr: nextpnr portable FPGA place and route tool · GitHub*. https://github.com/YosysHQ/nextpnr
53. *package_pins file ¶*. https://f4pga.readthedocs.io/projects/prjxray/en/latest/dev_database/part_specific/package_pins.html
54. *GitHub - YosysHQ/apicula: Project Apicula 🐝: bitstream documentation for Gowin FPGAs · GitHub*. https://github.com/yosyshq/apicula
55. *rp235x_hal::gpio - Rust*. https://docs.rs/rp235x-hal/latest/rp235x_hal/gpio/index.html
56. *GitHub - YosysHQ/prjtrellis-db: Project Trellis database · GitHub*. https://github.com/YosysHQ/prjtrellis-db
57. *GitHub - YosysHQ/prjtrellis: Documenting the Lattice ECP5 bit-stream format. · GitHub*. https://github.com/YosysHQ/prjtrellis
58. *legacy-mcux-sdk/devices/MIMXRT1062/drivers/fsl_iomuxc.h at main · nxp-mcuxpresso/legacy-mcux-sdk · GitHub*. https://github.com/nxp-mcuxpresso/legacy-mcux-sdk/blob/main/devices/MIMXRT1062/drivers/fsl_iomuxc.h
59. *func.rs - source*. https://docs.rs/rp2040-hal/latest/src/rp2040_hal/gpio/func.rs.html
60. *apicula/doc/filestructure.md at master · YosysHQ/apicula · GitHub*. https://github.com/YosysHQ/apicula/blob/master/doc/filestructure.md
61. *espressif/esp-idf/components/soc/esp32/include/soc/gpio_sig_map.h*. https://github.com/espressif/esp-idf/blob/master/components/soc/esp32/include/soc/gpio_sig_map.h
