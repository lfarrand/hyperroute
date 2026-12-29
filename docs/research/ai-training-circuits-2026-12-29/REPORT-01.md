# Circuit-Design Sources for a Reusable PCB Assistant

## Executive Summary

- **Start with file-scoped grants**: Glasgow explicitly offers 0BSD or Apache-2.0 for its design files, and Antmicro explicitly licenses its USB-C adapter project under Apache-2.0. Both are strong candidates, subject to dependency and notice review. [1] [3]
- **Count selected files, not an imagined corpus**: the inspected Glasgow revision contains **one PCB and three schematic files**; Antmicro’s adapter contains **one PCB and three schematic files**. These are not organization-wide totals. [2] [3]
- **Separate the release rights**: permission to copy covered data for training and redistribute it on license terms does not itself settle whether weights or outputs reproduce protected expression. Review weight and adapter release separately. [7] [60]
- **Manufacturer documentation is not automatically an open corpus**: checked terms include personal-use, internal-use and product-specific limits. NXP expressly restricts AI training for a particular MCP documentation service; that clause must not be generalized to every NXP document. [10] [11] [14]
- **Keep reciprocal material in a separate lane**: CERN-OHL-W/S and CC BY-SA can permit commercial use while attaching conditions to covered adaptations or source. Exclusion from unrestricted-weight training is a conservative policy, not a finding that all weights are legally derivatives. [9] [8] [46]
- **Treat simulation models separately**: OpenPE’s USB-C example distinguishes CERN-OHL-S hardware from an Apache-2.0 standalone SPICE library. Its simulation excludes USB PD negotiation and does not establish safe operating limits. [6] [6]
- **Plan to generate missing families**: the reviewed projects cover USB PD, embedded, FPGA, DDR, RF, motor and sensing examples, but do not establish a deep permissive and validated KiCad-plus-SPICE corpus for every requested power family. [3] [4] [6]
- **Do not rely on a single jurisdiction**: UK research copying, EU text-and-data-mining rules, US fair use, database rights and contracts differ. None is an automatic worldwide license to publish this commercial training set or its weights. [53] [54] [55] [57]

**Decision standard.** This audit is dated **29 December 2026**. “Eligible” means a promising *specified file set* for legal and engineering intake, not that all dependencies or downstream acts have been cleared. The proposed release is public weights and adapters usable commercially without downstream share-alike. This is not a legal opinion or a safety certification.

## Rights and selection framework

**A permissive source is a starting point, not a blanket grant over the assistant.** Track four permissions: (1) acquire and copy material for preprocessing and training, including temporary copies; (2) redistribute original and transformed training data; (3) distribute weights and adapters; and (4) permit downstream use, commercialization and outputs. Separately assess patents, trademarks, third-party libraries, simulation models and contractual access terms.

| Source status | Training copies | Publish original or adapted dataset | Unrestricted weights and adapters |
|---|---|---|---|
| **0BSD, MIT, BSD, Apache-2.0, CC0, CC BY or CERN-OHL-P**, when applicable to the actual files | Generally supported by the copying/use grant, subject to scope and other rights | Generally permitted subject to the applicable notices, attribution, change marking and other conditions | Preferred intake class; no automatic ruling on a particular trained artifact or output |
| **CC BY-SA or CERN-OHL-W/S** | Often possible on their terms | Possible with applicable attribution and reciprocity | Hold out under this product’s policy pending analysis of the actual artifact and use |
| **Noncommercial, internal-only, product-limited or no established grant** | Not approved for this commercial pipeline solely because material is public | No open redistribution right established | Exclude unless a separate agreement or applicable exception is documented |
| **Embedded symbol, footprint, model or firmware** | Review separately | Review separately | Do not assume it inherits the board’s license |

Apache-2.0 has notice and change requirements and an express patent grant within its defined scope. CC BY requires attribution and retention of applicable notices; it is not CC0. CERN-OHL-P permits conveyance under different terms but requires retained notices and a modification notice. Texts: https://www.apache.org/licenses/LICENSE-2.0 ; https://creativecommons.org/licenses/by/4.0/legalcode ; https://ohwr.org/cern_ohl_p_v2.txt . [79] [7]

**P is not W.** CERN-OHL-W’s reciprocal obligations cover the relevant source and modifications, while qualifying *External Material* interfacing through documented interfaces can remain separate. CERN-OHL-S treats inclusion of covered source in a larger work as modification and has broader complete-source obligations when conveying products. Texts: https://ohwr.org/cern_ohl_w_v2.txt and https://ohwr.org/cern_ohl_s_v2.txt . Whether particular weights are covered source, an adaptation, neither, or implicate other rights is fact- and jurisdiction-dependent. [9] [8] [80]

The **official KiCad libraries** are CC BY-SA 4.0 with a design-use exception; that exception has limits, particularly for redistributing library collections: https://www.kicad.org/libraries/license/ . KiCad’s application license does not automatically license every board made with it. OSHWA certification is a discovery signal, not a substitute for inspecting the project’s actual grant and non-open components. [50] [81]

## Manufacturer terms and reference designs

**Default decision: quarantine, not a claim that every supplier forbids all AI use.** Website, datasheet, application-note, reference-design, software and service licenses may differ. “No general AI grant identified” is not a finding of an express AI prohibition. The URLs identify checked primary terms or examples; check the agreement actually attached to each file and access method.

| Manufacturer | Checked terms and reference-material scope | AI and release assessment |
|---|---|---|
| **Infineon** | Website conditions restrict copying to noncommercial/personal, unmodified uses: https://www.infineon.com/legal/usage-terms?elqcsid=5948&elqcst=272 . An Arduino SBC repository contains design PDFs and an MIT text framed as a software license: https://github.com/Infineon/SBC-for-Arduino/blob/master/LICENSE . [10] [30] [31] | Hardware scope is **uncertain**; do not assume the PDFs are MIT because software is MIT. No blanket datasheet or AI-training grant identified. |
| **STMicroelectronics** | Site material is subject to personal-use conditions; separate reference-material terms limit evaluation/development around ST products and distribution: https://www.st.com/content/st_com/en/about/terms-of-use.html ; http://www.st.com/resource/en/license_agreement/open_platform_license_agreement.pdf . [24] [23] | No general corpus or weights grant found. ST AI tools are not themselves permission to train on ST documentation. |
| **Analog Devices** | Site content is limited to specified internal business/information uses; technical resources are for applications incorporating ADI products: https://www.analog.com/en/who-we-are/legal-and-risk-oversight.html ; https://www.analog.com/en/resources/reference-designs/reference-design-disclaimer.html . [12] [11] | Specific release: https://github.com/analogdevicesinc/education_tools/blob/master/LICENSE distinguishes **CC BY 4.0 Fritzing files**, **CC BY-SA 4.0 PCB design files**, and LTspice-specific terms. Clear a particular Fritzing file and dependencies before admission; hold SA PCBs and proprietary models separately. [29] |
| **Texas Instruments** | Site terms restrict copying/use; technical resources are for developing applications incorporating TI products: http://www.ti.com/en-us/legal/terms-conditions/terms-of-use ; https://www.ti.com/en-us/legal/important-notice-and-disclaimer ; reference-design notice https://www.ti.com/lit/df/tidrpw0/tidrpw0.pdf?ts=1787492177893 . [13] [15] [17] | Downloadable designs do not establish unrestricted dataset or model rights. No general AI-training grant identified. |
| **NXP** | General terms: https://www.nxp.com/company/about-nxp/terms-of-use:TERMSOFUSE . A **particular MCP documentation service** expressly restricts AI-training use: https://www.nxp.com/about/terms-of-use:TERMSOFUSE . [16] [14] | Honor the actual service restriction; do not assert it applies to all NXP content. No general permission for arbitrary datasheets or layouts identified. |
| **Microchip** | Reference-design terms restrict transfer and sublicensing and tie use to identified Microchip products; site terms address data mining and derivative use: https://www.microchip.com/en-us/about/license-agreement-reference-design ; https://www.microchip.com/en-us/about/legal-information/website-terms-and-conditions . [18] [20] | Not an open grant to republish designs or train a general commercial assistant. |
| **Renesas** | Checked reference-design terms provide limited, non-sublicensable permission tied to authorized device-specific end products: https://www.renesas.com/en/document/oth/renesas-software-licensing-agreement ; general notices https://www.renesas.com/en/legal-notices . [19] [22] | No general open training/data/weights grant identified. |
| **onsemi** | Website conditions allow a limited personal, noncommercial copy: http://www.onsemi.com/terms-of-use . [21] | No general AI or reference-design redistribution grant identified in the checked materials. |
| **Monolithic Power Systems** | Website terms specify limited personal, informational, noncommercial use: https://www.monolithicpower.com/en/legal-notice . Simulation tools have separate conditions: https://www.monolithicpower.com/en/dc-dc-designer-terms-of-service . [25] [26] | Gated CAD or simulation access is not a redistribution grant; no unrestricted training or weights grant identified. |
| **Würth Elektronik** | An application-note notice restricts copying or sharing: https://www.we-online.com/files/pdf1/ug003b_user-manual-_we-altium-database-library_20230404.pdf . API terms are purpose-limited: https://www.we-online.com/files/pdf1/terms-of-use-or-the-application-programmatic-interface.pdf . The KiCad repository has separate license PDFs: https://github.com/WurthElektronik/KiCad-Library . [28] [27] [82] | The library PDF’s substantive terms could not be verified here: **unknown, not necessarily unlicensed**. API/customer terms are not necessarily universal terms for every document. |

For all ten, the checked materials do **not** establish a blanket right to train, republish data and release unrestricted weights. Request a written grant covering specified revisions, copying and transformation, training, data publication, weights and adapters, commercial downstream use, and third-party model exclusions. A legitimately accessed application note can inform qualified human engineering review without placing its text, diagrams or models in a public training corpus.

## Open hardware sources and ranked candidates

**Rank file-level clarity first and technical relevance second.** Counts describe the specifically inspected files, not complete repository inventories. Branch URLs can change: pin a commit, hash every file and preserve the relevant license before intake. No board is represented as tested by this audit.

| Rank and domain | Actual files, inspected count and format | Grant and decision |
|---|---|---|
| **1. Glasgow rev C3 — digital instrumentation / FPGA** | **1** KiCad PCB: https://github.com/GlasgowEmbedded/glasgow/blob/main/hardware/boards/glasgow/revC3/glasgow.kicad_pcb ; **3** schematics: https://github.com/GlasgowEmbedded/glasgow/blob/main/hardware/boards/glasgow/revC3/glasgow.kicad_sch , https://github.com/GlasgowEmbedded/glasgow/blob/main/hardware/boards/glasgow/revC3/io_banks.kicad_sch and https://github.com/GlasgowEmbedded/glasgow/blob/main/hardware/boards/glasgow/revC3/io_buffer.kicad_sch . [2] | Explicit **0BSD or Apache-2.0** choice for code, docs and design files: https://github.com/GlasgowEmbedded/glasgow/blob/main/docs/manual/src/license.rst ; 0BSD text: https://github.com/GlasgowEmbedded/glasgow/blob/main/LICENSE-0BSD.txt . Review separate branding/manufacture guidance and dependencies. [1] [83] |
| **2. Antmicro USB-C Power Delivery adapter — PD and buck** | **1** PCB https://github.com/antmicro/usb-c-power-adapter/blob/main/usb-c-power-adapter.kicad_pcb ; **3** schematics https://github.com/antmicro/usb-c-power-adapter/blob/main/usb-c-power-adapter.kicad_sch , https://github.com/antmicro/usb-c-power-adapter/blob/main/dc-dc_converters.kicad_sch and https://github.com/antmicro/usb-c-power-adapter/blob/main/usb_pd.kicad_sch . [3] | **Apache-2.0** project: https://github.com/antmicro/usb-c-power-adapter/blob/main/LICENSE . Author specifies **12 V/55 W** continuous and up to **75 W** with active cooling; do not apply those figures to modifications without testing. Chip datasheets/models are not relicensed by the board grant. [3] [3] |
| **3. MIT Media Lab generic pan-tilt motor board — motor control** | **1** PCB https://github.com/mitmedialab/generic-pan-tilt-pcb/blob/main/generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb.kicad_pcb ; **4** schematics, including main https://github.com/mitmedialab/generic-pan-tilt-pcb/blob/main/generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb.kicad_sch and driver https://github.com/mitmedialab/generic-pan-tilt-pcb/blob/main/generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb_driver.kicad_sch . [4] | Project identifies **CERN-OHL-P-2.0**: https://github.com/mitmedialab/generic-pan-tilt-pcb ; text https://ohwr.org/cern_ohl_p_v2.txt . Review symbols and footprints. [84] |
| **4. Olimex ESP32-DevKit-LiPo rev D — embedded and battery power** | **1** PCB https://github.com/OLIMEX/ESP32-DevKit-LiPo/blob/master/HARDWARE/ESP32-DevKit-LiPo-Rev.D/ESP32-DevKit-Lipo_Rev_D.kicad_pcb ; **1** legacy schematic https://github.com/OLIMEX/ESP32-DevKit-LiPo/blob/master/HARDWARE/ESP32-DevKit-LiPo-Rev.D/ESP32-DevKit-Lipo_Rev_D.sch ; **1** KiCad netlist https://github.com/OLIMEX/ESP32-DevKit-LiPo/blob/master/HARDWARE/ESP32-DevKit-LiPo-Rev.D/ESP32-DevKit-Lipo_Rev_D.net . The netlist is not necessarily a runnable SPICE deck. [5] | Project states **Apache-2.0 hardware**, while software and documentation have different terms: https://github.com/OLIMEX/ESP32-DevKit-LiPo . Text https://www.apache.org/licenses/LICENSE-2.0 . Do not extend this to other Olimex boards. [43] |
| **5. Antmicro Kintex-410T — FPGA and DDR3L** | Project and inventory: https://github.com/antmicro/kintex-410t-devboard . KiCad hardware has hierarchical schematics and a PCB; **complete sheet count not established here**. [32] | Project-level **Apache-2.0**: https://github.com/antmicro/kintex-410t-devboard/blob/main/LICENSE . Inspect actual sheets, footprints and third-party IP before admission. [32] |
| **6. OpenPE standalone SPICE library — power model** | **1** library: https://github.com/Open-Power-Electronics/OpenPE/blob/main/examples/usb-c-buck-boost/models/OpenPE_USB.lib . This is a model library, **not a complete independent deck**. [6] | The example explicitly says OpenPE-authored standalone libraries use **Apache-2.0**: https://github.com/Open-Power-Electronics/OpenPE/blob/main/examples/usb-c-buck-boost/LICENSES/LICENSE-OpenPE.txt . Inspect content and upstream notices; the accompanying hardware has different terms. [6] |
| **7. Ngspice analog examples — LDO and instrumentation** | Two `.cir` decks: https://github.com/bradleybeatz1313/ngspice-analog-simulations/blob/main/simulations/power-supply/ldo-transient.cir and https://github.com/bradleybeatz1313/ngspice-analog-simulations/blob/main/simulations/op-amp/instrumentation-amp.cir . **2 files identified by inventory**, not validation of the entire collection. [75] [76] | Project identifies MIT terms: https://github.com/bradleybeatz1313/ngspice-analog-simulations . Verify its exact license, included models, behavior and authorship before ingestion. Treat as low-confidence educational seeds, not product designs. [77] |

**Other requested projects and boundaries**

| Project | Audit decision |
|---|---|
| **Antmicro LPDDR4 test board** | Additional DDR candidate with project Apache-2.0: https://github.com/antmicro/lpddr4-test-board . Capture actual board/schematic files and external library terms at a pinned revision; count not verified here. [33] |
| **Great Scott Gadgets URTI** | RF instrumentation mainboard with KiCad files and CERN-OHL-P project license: https://github.com/greatscottgadgets/urti-mainboard . Enumerate files and dependencies before intake; complete sheet count not established here. [34] [34] |
| **ProtoCentral Sensything** | Mixed-signal sensing/AFE hardware identifies CERN-OHL-P; firmware and hardware have separate scopes: https://github.com/Protocentral/protocentral_sensything_hardware . Confirm per-board files and models. [35] [35] |
| **CERN OHWR** | Hosting or an OHL label does not establish the variant or file coverage. Inspect each project; P is preferred, while W and S go to the reciprocal lane: https://ohwr.org/licences . [78] |
| **OSHWA projects** | Certification is a discovery and documentation signal, not a substitute for the copyright license, source scope or review of non-open components: https://certification.oshwa.org/ . [51] [52] |
| **ULX3S** | FPGA source has a **modified MIT-style license with logo/silkscreen conditions**, not ordinary MIT: https://github.com/emard/ulx3s/blob/master/LICENSE.md . Review conditions before reuse. [36] [37] |
| **SatNOGS** | The checked rotator controller uses CERN OHL **v1.2**; broader current Libre Space policy refers to OHL-S v2 for hardware. Evaluate each revision: https://gitlab.com/librespacefoundation/satnogs/satnogs-rotator-controller/-/tree/master ; https://www.libre.space/licensing . Hold out pending advice. [38] [39] |
| **BeagleBoard** | BeagleConnect Freedom has KiCad hardware and repository metadata indicating CC BY 4.0, but this audit did not establish a sufficiently explicit file-specific grant: https://github.com/beagleboard/beagleconnect-freedom . Hold pending scope confirmation. BeagleV-Fire documentation and repository signals also need separate reconciliation. [40] [40] [41] |
| **MNT Reform** | Hardware is **CERN-OHL-S-2.0**, docs/photos **CC BY-SA**, and software has separate terms: https://source.mnt.re/reform/reform/-/tree/main . Commercial use can be possible on applicable terms; keep source out of the unrestricted-weight lane without a separate decision. [42] |
| **Olimex** | The ESP32 revision above has clear hardware terms; other boards have different terms, including OHL-S examples. Do not apply one grant organization-wide. [43] [44] |
| **SparkFun** | Its KiCad component library states **CC BY 4.0**: https://github.com/sparkfun/SparkFun-KiCad-Libraries . A separate default KiCad setup includes **CC BY-SA** hardware material: https://github.com/sparkfun/SparkFun_Default_KiCad_Setup/blob/main/LICENSE.md . Review third-party parts and 3D assets independently. [45] [46] |
| **Adafruit** | A checked breakout design uses **CC BY-SA 3.0**, not a blanket permissive grant: https://github.com/adafruit/Adafruit-DS3231-Precision-RTC-Breakout-PCB . Useful open hardware, but in the reciprocal lane for this use case. [47] |
| **KiCad demos** | Directory https://github.com/KiCad/kicad-source-mirror/tree/master/demos . Demos and upstream assets have different licenses; KiCad software terms are not a blanket grant. Tiny Tapeout’s own demo identifies an Apache hardware release: https://github.com/tinytapeout/tt-demo-pcb . Resolve the particular demo and revision. [48] [49] |
| **OpenPE USB-C buck-boost** | Source and simulation: https://github.com/Open-Power-Electronics/OpenPE/tree/main/examples/usb-c-buck-boost . **Hardware** is CERN-OHL-S; the separate OpenPE-authored standalone model library is Apache-2.0. Do not transfer the latter grant to the board. [6] [6] |

**Coverage gaps.** These projects provide examples of embedded design, USB PD/power, motor interfaces, FPGA/DDR, RF, instrumentation and sensing. They do not establish adequate permissive coverage for **flyback, LLC, PFC, high-voltage isolation, eFuse or safety-qualified gate-drive layouts**. An LLC directory in an unverified simulation repository is not sufficient license evidence. Report these as gaps rather than treating vendor reference designs as open. [85] [6]

## Jurisdictional risks

**Use licenses and grants as the primary release basis; exceptions are contingent fallbacks.** Schematics, board drawings, documentation and creative selection/arrangement may attract copyright; facts, methods and equations must be distinguished from their particular presentation. The US statutory exclusion for ideas, procedures and systems does not establish that a complete schematic or PCB is unprotected. [61]

* **United Kingdom.** Section 29A permits qualifying copies for text-and-data analysis for the sole purpose of **noncommercial research**, subject to lawful access and conditions. It is not an obvious basis for commercial training and publication. Its contract-override rule is specific to that exception: https://www.legislation.gov.uk/ukpga/1988/48/section/29A . UK database right may be infringed by extracting or reutilising a substantial part; repeated systematic extraction of small parts may count: https://www.legislation.gov.uk/uksi/1997/3032/regulation/16 . [53] [57]
* **European Union.** DSM Directive Article 4 permits text-and-data mining of lawfully accessible works subject to an effective rights reservation, including machine-readable reservation for online content, and retention only as long as necessary. National implementation and Article 3 research rules matter. It is not a general license to republish a dataset: https://eur-lex.europa.eu/eli/dir/2019/790/oj/eng . Database rights can separately restrict substantial and certain repeated systematic extraction: https://eur-lex.europa.eu/eli/dir/1996/9/2019-06-06/eng . [54] [58] [56]
* **United States.** Fair use under 17 USC §107 is fact-specific, including purpose, nature, amount and market effects: https://www.law.cornell.edu/uscode/text/17/107 . The US Copyright Office’s generative-AI training report describes possible outcomes rather than a universal rule: https://www.copyright.gov/ai/Copyright-and-Artificial-Intelligence-Part-3-Generative-AI-Training-Report-Pre-Publication-Version.pdf?page=37&stream=top . Acquisition, memorization, substitutes and deployment matter; fair use does not automatically settle contract or foreign-law claims. [55] [59] [60]

**Contracts and databases.** A click-through, account, API or reference-design agreement may apply to publicly readable material, subject to formation, scope, enforceability, mandatory rules and jurisdiction. A website footer, access metadata and a signed license are not interchangeable. Database rights can exist independently of copyright in individual entries. Record lawful access and any machine-readable reservation at collection time. [86] [56]

## Clean-room circuit generation and validation

**Use auditable separation between specifications and implementation, not merely a claim of originality.** Independent work reduces copying risk; it does not negate patents, safety requirements, component conditions or the need for legal review.

1. **Specification team:** formulate functional requirements as facts and independently derived constraints: input/output ranges, power, bandwidth, temperature, isolation class, load behavior, EMI targets and limits. Record source and access rights. Do not pass vendor drawings, copied descriptions, PCB geometries, proprietary models or example text to the implementation team unless cleared.
2. **Implementation team:** create topology representations, values, connectivity, placement and routing from the specifications. Use cleared or independently authored symbols and models. Randomize only within physical and safety constraints; preserve seeds, equations, assumptions, units and file hashes.
3. **Independent review:** check dimensional consistency, connectivity, extreme cases and accidental similarity against controlled reference material. Log rejections and approvals. Split training, validation and test by **design family and provenance**, not adjacent parameter variants.
4. **Release manifest:** list generator version, code and data licenses, source grants, commit/hash, public source URLs, library/model notices, transformations, exclusions and test reports. Supply a license bundle for redistributed data and separately decide what accompanies weights and adapters.

### Family-specific generation and test matrix

These are **acceptance targets**, not certified designs. Ideal equations assume the simplified regime stated; component ratings, control compensation and margins need independent engineering. Use KCL/KVL, inductor volt-second balance, capacitor charge balance and energy conservation as the general framework. [65] [66]

| Family | Independently generate | Minimum SPICE/KiCad acceptance checks |
|---|---|---|
| **Buck** | Ideal CCM starting point: output voltage approximately equals duty cycle times input voltage; vary input, frequency, inductance, capacitance and load. | Startup, load steps, ripple, current limits, device stress and hot-loop placement; test discontinuous conduction separately. |
| **Boost** | Ideal CCM starting point: output voltage approximately equals input voltage divided by one minus duty cycle. | Startup/inrush, switch and diode stress, current limit, recovery and duty extremes. |
| **Flyback** | Turns ratio, magnetizing inductance, reflected voltage and isolated outputs from energy/duty constraints. | Peak current, transformer reset, leakage/clamp stress, isolation, startup and overload; an ideal transformer is not a safety model. [67] [68] |
| **LLC resonant** | Resonant L/C, magnetizing inductance, turns ratio, switching frequency and load. | Sweep input/load/frequency, tank current, device stress, startup and light load; validate parasitics. [71] |
| **PFC** | Constrained boost-PFC stage with line range/frequency, bus target, current shaping and hold-up requirements. | Line-cycle behavior, current distortion, bus overshoot and faults; mains testing requires specialist review. |
| **Gate drive** | Gate charge, drive voltage/resistance, dead time, bias and protection. | Turn-on/off, shoot-through, gate overshoot, undervoltage lockout, propagation skew and parasitics; minimize gate-loop area and provide local bypass. [69] |
| **LDO** | Dropout, pass-device thermal loss and output capacitor/load ranges. | Line/load transients, dropout, stability across ESR/capacitance, current limit and approximate dissipation equal to voltage drop times output current. |
| **eFuse** | Current limit, trip delay, inrush, reverse behavior and thermal shutdown. | Capacitive startup, short circuit, hot-plug and recovery; check safe operating area and trace current. |
| **USB PD** | Separate analog power path, CC detection, policy/protocol behavior and protection; vary source/sink profiles. | Attach/detach, no-contract default, negotiation and voltage transitions with protocol-aware tests. A fixed-voltage SPICE source cannot validate PD. [87] [6] |
| **Op amp** | Feedback topology from gain, bandwidth, supply and common-mode limits. | DC operating point, AC gain/phase, input/output swing, stability, noise and load. |
| **ADC** | Resolution, reference, sample rate, input driver and anti-alias filter. | Settling against an error budget, reference loading, noise and input limits; require an appropriate converter model. |
| **AFE / instrumentation** | Sensor impedance, gain, common-mode range, offset, noise and filtering. | Input overload, common-mode rejection, bias-return paths, transient recovery and PCB leakage. |
| **RF matching** | Complex source/load impedance, target frequency, loss and tolerances; independently solve matching network. | AC/S-parameter and tolerance sweep, transmission lines, component parasitics and enclosure; VNA verification. [72] |
| **EMI filter** | Conducted-noise bands, source/load impedances, damping and safety-rated component constraints. | Differential/common-mode response, resonance, startup and hot-loop coupling; physical pre-compliance testing remains essential. [73] |
| **Kelvin sensing** | Separate force/sense connections, measurement point and current range. | Resistance/inductance error, sense-pair routing, common-mode transients, fault paths and thermal EMFs. [88] |
| **Isolation** | Working voltage, transients, insulation type, pollution degree, altitude and applicable standard. | All-layer creepage/clearance, isolator/transformer ratings, barrier slots, coupling and faults; independent certification where applicable. [70] |

### Acceptance gates

**SPICE.** Establish model provenance and simulator compatibility; reject missing, encrypted or unlicensed includes. Run operating-point, DC, transient and AC analyses as appropriate. Sweep inputs, loads, tolerances and temperature; compare against hand-derived bounds and conservation. Check convergence with smaller time steps and suitable integration methods. Preserve failures instead of silently dropping hard cases. Small-signal AC linearizes around the operating point and does not establish large-signal switching behavior. Ngspice guidance: https://ngspice.sourceforge.io/modelparams.html ; analysis manual: https://ngspice.sourceforge.io/docs/ngspice-html-manual/manual.xhtml . [62] [63]

**KiCad.** Require load/save with a pinned version; run ERC and PCB DRC using the official CLI, compare schematic and PCB connectivity, refill zones, check unrouted nets and documented waivers, and export netlists and fabrication outputs. Review symbol pin numbers, footprint pads, polarity, grounding, stackup, current density, thermal paths, clearances, return paths and markings. Parse exports back and compare connectivity. Zero DRC errors do not prove engineering correctness or safety. Documentation: https://docs.kicad.org/10.0/en/cli/cli.pdf . [64] [89]

**Physical validation.** Prototype representative designs using protected supplies and appropriately rated equipment. Measure efficiency, transients, temperature and EMI; test faults under qualified safety procedures. Require human sign-off for mains, isolation, batteries, RF, motor power and high current. A vendor document can inform a qualified reviewer without its diagrams or proprietary models becoming training data. [74] [70]

## Synthesis

On **rights**, start with the specified Glasgow, Antmicro, MIT Media Lab and Olimex files, preserving notices and clearing dependencies. On **coverage**, supplement real designs with reviewed SPICE material and original generation; the permissive sample is stronger for digital/embedded/PD than for mains power, isolation and complete model-backed analog projects. On **release risk**, hold out reciprocal and restricted material from the initial unrestricted-weight run, retain an exclusion ledger, and have counsel assess the actual dataset, weights and intended downstream use.

**Go/no-go gates:** (1) every input has a pinned, reviewable grant or documented lawful basis; (2) dependencies and model files have independent clearance; (3) data and weight publication are separately approved; (4) ERC/DRC and simulation reports meet documented thresholds or carry explicit waivers; and (5) safety-critical outputs receive expert review and physical testing. If a gate fails, omit the material or obtain a specific grant rather than treating availability, certification, a badge or a simulation as permission. [1] [3] [50] [62]

## References

1. *GlasgowEmbedded/glasgow/docs/manual/src/license.rst*. https://github.com/GlasgowEmbedded/glasgow/blob/main/docs/manual/src/license.rst
2. *glasgow/hardware/boards/glasgow/revC3 at main · GlasgowEmbedded/glasgow · GitHub*. https://github.com/GlasgowEmbedded/glasgow/tree/main/hardware/boards/glasgow/revC3
3. *GitHub - antmicro/usb-c-power-adapter: PCB desgin which negotiates power profile over USB-C Power Delivery and exposes negotiated power rail on a wire-to-board connector · GitHub*. https://github.com/antmicro/usb-c-power-adapter
4. *generic-pan-tilt-pcb/generic-pan-tilt-motor-pcb at main · mitmedialab/generic-pan-tilt-pcb · GitHub*. https://github.com/mitmedialab/generic-pan-tilt-pcb/tree/main/generic-pan-tilt-motor-pcb
5. *ESP32-DevKit-LiPo/HARDWARE/ESP32-DevKit-LiPo-Rev.D at master · OLIMEX/ESP32-DevKit-LiPo · GitHub*. https://github.com/OLIMEX/ESP32-DevKit-LiPo/tree/master/HARDWARE/ESP32-DevKit-LiPo-Rev.D
6. *OpenPE/examples/usb-c-buck-boost at main · Open-Power-Electronics/OpenPE · GitHub*. https://github.com/Open-Power-Electronics/OpenPE/tree/main/examples/usb-c-buck-boost
7. *CERN Open Hardware Licence Version 2 – Permissive – Open Source Initiative*. https://opensource.org/license/CERN-OHL-P-2.0
8. *CERN Open Hardware Licence Version 2 – Strongly Reciprocal – Open Source Initiative*. https://opensource.org/license/CERN-OHL-S-2.0
9. *CERN Open Hardware Licence Version 2 – Weakly Reciprocal – Open Source Initiative*. https://opensource.org/license/CERN-OHL-W-2.0
10. *Terms of Use | Infineon Technologies*. https://www.infineon.com/legal/usage-terms?elqcsid=5948&elqcst=272
11. *Reference Designs Disclaimer | Analog Devices*. https://www.analog.com/en/resources/reference-designs/reference-design-disclaimer.html
12. *Legal and Risk | Analog Devices*. https://www.analog.com/en/who-we-are/legal-and-risk-oversight.html
13. *Texas Instruments Online Terms of Use | TI.com*. http://www.ti.com/en-us/legal/terms-conditions/terms-of-use
14. *Terms of Use | NXP Semiconductors*. https://www.nxp.com/about/terms-of-use:TERMSOFUSE
15. *Important notice and disclaimer | TI.com*. https://www.ti.com/en-us/legal/important-notice-and-disclaimer
16. *https://www.nxp.com/company/about-nxp/terms-of-use:TERMSOFUSE*. https://www.nxp.com/company/about-nxp/terms-of-use:TERMSOFUSE
17. *IMPORTANT NOTICE FORTIDESIGNINFORMATIONANDRESOURCES*. https://www.ti.com/lit/df/tidrpw0/tidrpw0.pdf?ts=1787492177893
18. *Reference Designs License Agreement | Microchip Technology*. https://www.microchip.com/en-us/about/license-agreement-reference-design
19. *(PDF) Software Licensing Agreement | Renesas*. https://www.renesas.com/en/document/oth/renesas-software-licensing-agreement
20. *Website Terms of Use | Microchip Technology*. https://www.microchip.com/en-us/about/legal-information/website-terms-and-conditions
21. *Terms Of Use | onsemi*. http://www.onsemi.com/terms-of-use
22. *Legal Notices*. https://www.renesas.com/en/legal-notices
23. *http://www.st.com/resource/en/license_agreement/open_platform_license_agreement.pdf*. http://www.st.com/resource/en/license_agreement/open_platform_license_agreement.pdf
24. *Terms of Use - STMicroelectronics*. https://www.st.com/content/st_com/en/about/terms-of-use.html
25. *Legal Notice*. https://www.monolithicpower.com/en/legal-notice
26. *DC DC Designer Terms of Service*. https://www.monolithicpower.com/en/dc-dc-designer-terms-of-service
27. *Terms of Use For the Application Programmatic Interface*. https://www.we-online.com/files/pdf1/terms-of-use-or-the-application-programmatic-interface.pdf
28. *APPLICATION NOTE - UG003*. https://www.we-online.com/files/pdf1/ug003b_user-manual-_we-altium-database-library_20230404.pdf
29. *education_tools/LICENSE at master · analogdevicesinc/education_tools · GitHub*. https://github.com/analogdevicesinc/education_tools/blob/master/LICENSE
30. *SBC-for-Arduino/Schematics_Layout_Datasheet at master · Infineon/SBC-for-Arduino · GitHub*. https://github.com/Infineon/SBC-for-Arduino/tree/master/Schematics_Layout_Datasheet
31. *SBC-for-Arduino/LICENSE at master · Infineon/SBC-for-Arduino · GitHub*. https://github.com/Infineon/SBC-for-Arduino/blob/master/LICENSE
32. *GitHub - antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard
33. *GitHub - antmicro/lpddr4-test-board: Experimental development board interfacing Xilinx Kintex-7 FPGA with LPDDR4 SDRAM · GitHub*. https://github.com/antmicro/lpddr4-test-board
34. *GitHub - greatscottgadgets/urti-mainboard: Mainboard of URTI, the Universal Radio Test Instrument · GitHub*. https://github.com/greatscottgadgets/urti-mainboard
35. *GitHub - Protocentral/protocentral_sensything_hardware: Hardware files for Sensything · GitHub*. https://github.com/Protocentral/protocentral_sensything_hardware
36. *GitHub - emard/ulx3s: PCB for ULX3S FPGA R&D board · GitHub*. https://github.com/emard/ulx3s
37. *ulx3s/LICENSE.md at master · emard/ulx3s · GitHub*. https://github.com/emard/ulx3s/blob/master/LICENSE.md
38. *librespacefoundation / SatNOGS / satnogs-rotator-controller · GitLab*. https://gitlab.com/librespacefoundation/satnogs/satnogs-rotator-controller/-/tree/master
39. *Licensing — Libre Space Foundation*. https://www.libre.space/licensing
40. *GitHub - beagleboard/beagleconnect-freedom · GitHub*. https://github.com/beagleboard/beagleconnect-freedom
41. *BeagleV-Fire — BeagleBoard Documentation*. https://docs.beagleboard.org/boards/beaglev/fire
42. *Reform / reform · GitLab*. https://source.mnt.re/reform/reform/-/tree/main
43. *GitHub - OLIMEX/ESP32-DevKit-LiPo: Open Source Hardware OSHW ESP32 development board designed with KiCAD to be pin to pin compatible with Espressif ESP32-DevKitC, but with additional LiPo charger and battery · GitHub*. https://github.com/OLIMEX/ESP32-DevKit-LiPo
44. *GitHub - OLIMEX/ESP32-S3-DevKit-LiPo: ESP32-S3 development board with JTAG/USB-OTG and LiPo charger · GitHub*. https://github.com/OLIMEX/ESP32-S3-DevKit-LiPo
45. *GitHub - sparkfun/SparkFun-KiCad-Libraries: SparkFun's KiCad Libraries · GitHub*. https://github.com/sparkfun/SparkFun-KiCad-Libraries
46. *SparkFun_Default_KiCad_Setup/LICENSE.md at main · sparkfun/SparkFun_Default_KiCad_Setup · GitHub*. https://github.com/sparkfun/SparkFun_Default_KiCad_Setup/blob/main/LICENSE.md
47. *GitHub - adafruit/Adafruit-DS3231-Precision-RTC-Breakout-PCB: PCB files for the Adafruit DS3231 Precision RTC Breakout · GitHub*. https://github.com/adafruit/Adafruit-DS3231-Precision-RTC-Breakout-PCB
48. *kicad-source-mirror/demos at master · KiCad/kicad-source-mirror · GitHub*. https://github.com/KiCad/kicad-source-mirror/tree/master/demos
49. *GitHub - TinyTapeout/tt-demo-pcb: Demo board for TT04 and beyond · GitHub*. https://github.com/tinytapeout/tt-demo-pcb
50. *Libraries License*. https://www.kicad.org/libraries/license
51. *OSHWA Certification Process - Hardware*. http://certification.oshwa.org/process/hardware.html
52. *Open Source Hardware Certification Version 1*. https://www.oshwa.org/2015/09/19/open-source-hardware-certification-version-1
53. *Copyright, Designs and Patents Act 1988, section 29A*. https://www.legislation.gov.uk/ukpga/1988/48/section/29A
54. *Directive - 2019/790 - EN - dsm - EUR-Lex - European Union*. https://eur-lex.europa.eu/eli/dir/2019/790/oj/eng
55. *17 U.S.C. § 107: Limitations on exclusive rights: Fair use*. https://uscode.house.gov/us/usc/119-136/t17/s107
56. *Directive 96/9/EC of the European Parliament and of the Council of 11 March 1996 on the legal protection of databases*. https://www.legislation.gov.uk/eudr/1996/9/article/7
57. *The Copyright and Rights in Databases Regulations 1997*. https://www.legislation.gov.uk/uksi/1997/3032/regulation/16
58. *EUR-Lex - 01996L0009-20190606 - EN - EUR-Lex*. https://eur-lex.europa.eu/eli/dir/1996/9/2019-06-06/eng
59. *Copyright and Artificial Intelligence, Part 3: Generative AI Training Pre-Publication Version*. https://www.copyright.gov/ai/Copyright-and-Artificial-Intelligence-Part-3-Generative-AI-Training-Report-Pre-Publication-Version.pdf??ref=localdialog.com
60. *Copyright and Artificial Intelligence, Part 3: Generative AI Training Pre-Publication Version*. https://www.copyright.gov/ai/Copyright-and-Artificial-Intelligence-Part-3-Generative-AI-Training-Report-Pre-Publication-Version.pdf?page=37&stream=top
61. *17 U.S.C. § 102: Subject matter of copyright: In general*. https://uscode.house.gov/us/usc/119-154/t17/s102
62. *Ngspice User's ManualVersion 47+(ngspice development version)*. https://ngspice.sourceforge.io/docs/ngspice-html-manual/manual.xhtml
63. *Spice models and model parameters for ngspice circuit simulator*. https://ngspice.sourceforge.io/modelparams.html
64. *KiCad Command-Line Interface*. https://docs.kicad.org/10.0/en/cli/cli.pdf
65. *6.334 Power Electronics*. https://ocw.mit.edu/courses/6-334-power-electronics-spring-2007/888fe7fe65dbb6f11dc903f8caaa38f3_ch5.pdf
66. *Lecture 6: DC/DC, Part 2*. https://ocw.mit.edu/courses/6-622-power-electronics-spring-2023/mit6_622_s23_lec06.pdf
67. *Lecture 13: Isolated DC/DC Converters, Part 1*. https://ocw.mit.edu/courses/6-622-power-electronics-spring-2023/mit6_622_s23_lec132.pdf
68. *How to Approach a Power-Supply Design – Part 6*. https://www.ti.com/lit/ab/slvafk6/slvafk6.pdf?ref_url=https%253A%252F%252Fwww.ti.com%252Ftool%252FPOWERSTAGE-DESIGNER&ts=1795627335710
69. *Using the EiceDRIVER™ 2EDi product family of dual-channel functional and reinforced isolated MOSFET gate drivers*. https://www.infineon.com/assets/row/public/documents/24/42/infineon-gatedriverics-eicedriver-2edi-using-the-eicedriver-2edi-family-applicationnotes-en.pdf
70. *Digital Isolator Design Guide (Rev. G)*. https://www.ti.com/lit/an/slla284g/slla284g.pdf?ref_url=https%253A%252F%252Fwww.google.com%252F&ts=1789539915596
71. *Bias Supply Design for Isolated Gate Driver Using UCC25800-Q1 (Rev. A)*. https://www.ti.com/lit/an/sluaab9a/sluaab9a.pdf
72. *ATA8510 RF Matching Recommendations*. https://ww1.microchip.com/downloads/aemDocuments/documents/WSG/ApplicationNotes/ApplicationNotes/ATA8510-ATA8515-ATA8210-ATA8215-ATA8710-RF-Matching-Recommendation-00004061.pdf
73. *TECHNIQUES TO REDUCE ELECTROMAGNETIC INTERFERENCE IN AUTOMOTIVE APPLICATIONS*. https://www.allegromicro.com/-/media/files/application-notes/an296410-techniques-to-reduce-emi.pdf?sc_lang=en
74. *LAYOUT GUIDELINES FOR PCB LAYOUT OF MOTOR GATE DRIVERS*. https://www.allegromicro.com/-/media/files/application-notes/an296278-pcb-layout-of-motor-gate-drivers.pdf?sc_lang=en
75. *ngspice-analog-simulations/simulations/power-supply at main · bradleybeatz1313/ngspice-analog-simulations · GitHub*. https://github.com/bradleybeatz1313/ngspice-analog-simulations/tree/main/simulations/power-supply
76. *ngspice-analog-simulations/simulations/op-amp at main · bradleybeatz1313/ngspice-analog-simulations · GitHub*. https://github.com/bradleybeatz1313/ngspice-analog-simulations/tree/main/simulations/op-amp
77. *GitHub - bradleybeatz1313/ngspice-analog-simulations: Parameterized analog circuit simulation library — Ngspice · GitHub*. https://github.com/bradleybeatz1313/ngspice-analog-simulations
78. *Licences*. https://ohwr.org/licences
79. *usb-c-power-adapter/LICENSE at main · antmicro/usb-c-power-adapter · GitHub*. https://github.com/antmicro/usb-c-power-adapter/blob/main/LICENSE
80. *faq · Wiki · Open Hardware Repository / Projects / CERN Open Hardware Licence · GitLab*. https://ohwr.org/project/cernohl/wikis/faq
81. *Best Practices for Open Source Hardware 1.0 | OSHWA*. https://oshwa.org/resources/sharing-best-practices
82. *GitHub - WurthElektronik/KiCad-Library: KiCad Libraries for Würth Elektronik Products*. https://github.com/WurthElektronik/KiCad-Library
83. *Building hardware - Glasgow Interface Explorer*. https://glasgow-embedded.org/en/build.html
84. *GitHub - mitmedialab/generic-pan-tilt-pcb: Generic Pan Tilt PCB sources · GitHub*. https://github.com/mitmedialab/generic-pan-tilt-pcb
85. *GitHub - labtroll/KiCad-Simulations: KiCad schematics and ngspice simulations originally published by Holger Vogt · GitHub*. https://github.com/labtroll/KiCad-Simulations
86. *Copyright and Rights in Databases Regulations 1997, PART III*. https://www.legislation.gov.uk/uksi/1997/3032/part/III
87. *Source Power Requirements Compliance Test Specification*. https://www.usb.org/sites/default/files/USB-C%20Source%20Power%20Test%20Specification%20V1.2%202026%2011%2004.pdf
88. *MT-031: Grounding Data Converters and Solving the Mystery of "AGND" and "DGND"*. https://www.analog.com/media/en/training-seminars/tutorials/MT-031.pdf
89. *KiCad Command-Line Interface*. https://docs.kicad.org/9.0/ur/cli/cli.pdf
