# Permissive Open Hardware for Engineering Model Training

## Executive Summary

- **The 30-repository target is not met.** This shortlist contains **23 board candidates across 17 repositories**, not 30 independently verified repositories. Several still need file-level provenance and engineering review before ingestion.
- **Non-GitHub laboratory sources are represented:** AWI’s GitLab hosts two directly verified KiCad sensor-interface projects, i1 and i2. Their OSHWA registrations identify the hardware license as CERN-OHL-P-2.0. [1] [2] [4] [5]
- **Best high-speed candidate:** CHIPS Alliance’s FPGA Candelabra combines an XCVU13P FPGA with DDR4, FMC and PCIe; four related boards provide smaller interface examples. They are **five boards in one repository**, not five independent repositories. [9] [10]
- **Best industrial integration candidate:** Polaris has a six-layer RZ/G2L carrier, 449 parts and 12 schematic sheets, including isolated field communications and multiple power rails. Its published check reports **24 unconnected items**, so it should not be treated as a known-good routing target without review. [28] [30]
- **Useful counterexamples are available:** Queen’s four-layer payload board was used at competition, but its designer reports swapped I²C lines and hot stepper drivers. Preserve those caveats as labels rather than treating every published route as optimal. [23] [23]
- **License scope matters:** Teklabs explicitly separates CERN-OHL-P-2.0 hardware, MIT scripts, CC-BY-4.0 documentation and manufacturer-owned datasheets. A repository-level badge alone is insufficient. [34]
- **Commercial model use needs legal review:** the licenses support broad use and distribution of their covered material, but the cited texts do not expressly resolve every question about model training or trained-weight redistribution. Retain notices and review third-party material and applicable law. [39] [17]

## Eligibility and licensing

**Decision rule:** the main shortlist below requires a public repository, an allowed project or hardware license, and an observed native KiCad PCB–schematic pair. It is a **screening shortlist, not a legal clearance or fabrication approval**. “Not verified” means the information was not established in the available evidence; it does not mean the information is absent from the files.

The applicable allowlist is Apache-2.0, MIT, BSD-2-Clause, BSD-3-Clause, CC0-1.0, 0BSD, CERN-OHL-P-2.0, SHL-2.1 and CC-BY-4.0. CERN-OHL-P is distinct from the weakly and strongly reciprocal CERN-OHL-W and CERN-OHL-S variants, which do not satisfy this task’s filter. [39]

**Tier 2** below means a proposed placement or routing learning task. **Tier 3** means a proposed signal-integrity, EMC, power or RF analysis task. These are assessments of training potential, not claims that the design has passed SI, EMC, thermal or mission qualification.

Each directory link below is the exact observed location of the named pair; repository and license links are supplied separately. Unless a row says otherwise, its layer count and KiCad major version were **not verified**. OSHWA UIDs are given only where matched to the project; an omitted UID is **not a claim of non-certification**.

For MIT or Apache projects whose root license is presented for the repository rather than in a hardware-specific notice, the shortlist treats it as the project’s stated license, subject to checking individual files, submodules and third-party libraries. The Teklabs notice illustrates why that last step is material. [34]

## Laboratories and non-GitHub forges

**AWI i1 and i2 are the strongest non-GitHub leads:** both have observable native pairs and explicit CERN-OHL-P-2.0 hardware licensing. They are related modules, so split training and evaluation by project family as well as by board. [1] [2] [3]

| Board and repository | Exact pair directory and hardware license | Layers; KiCad | Subsystem and distinct training value |
|---|---|---|---|
| 1. AWI OSBK i1 | `electronics/kicad`: `i1.kicad_pcb`, `i1.kicad_sch`; LICENSE.md, **CERN-OHL-P-2.0** | Not verified; **9** | RP2040 and up to six analog inputs; **T2** mixed-signal placement and **T3** analog power/noise separation. OSHWA **DE000169**, certified version 1.2. [47] [4] |
| 2. AWI OSBK i2 | `electronics/kicad`: `i2.kicad_pcb`, `i2.kicad_sch`; LICENSE.md, **CERN-OHL-P-2.0** | Not verified; **9** | Digital-sensor interface; **T2** connector/MCU placement and modular interfaces. OSHWA **DE000170**, certified version 1.1. [2] [3] [5] |
| 3. BatGizmo Logger | Repository root: `BatGizmo-logger.kicad_pcb`, `BatGizmo-logger.kicad_sch`; LICENSE.md, **CERN-OHL-P-2.0** | Not verified; **8.x** | STM32U5, IM73A135 ultrasonic microphone, SD and USB; **T3** sensitive analog front-end versus digital logging. [6] |
| 4. COSMIIC Wireless Link | `PCB/KiCAD`: `CSMC001.kicad_pcb`, `CSMC001.kicad_sch`; LICENSE.txt, **CERN-OHL-P-2.0** | **4**; version not verified | Wireless-link PCB; **T2** compact placement and **T3** wireless/EMC review. The four-layer count comes from an independent board rendering, not a qualification report. [7] [8] [48] |

**Additional AWI leads—not counted:** m1, m2, m3, and c1 describe always-on logging, SD buffering, power saving and network/PoE respectively. Their project pages state permissive licensing, but the available directory renderings did not establish an exact PCB–schematic pair for each. In particular, m3’s README describes an electronics directory while the observed root listing does not establish that it is present. Resolve the files before promotion. [49] [50] [51] [52]

## Open silicon and FPGA boards

**CHIPS Alliance’s collection offers a coherent progression from a complex FPGA carrier to mezzanines and debug adapters.** All five entries below are in one repository, with the repository’s Apache-2.0 LICENSE. Check each subproject’s notices and linked libraries before commercial ingestion. Layer count and KiCad version were not verified for these five. [9] [15]

| Board | Exact directory and native pair | Engineering value |
|---|---|---|
| 5. FPGA Candelabra | `fpga_candelabra`: `fpga_candelabra.kicad_pcb` and `fpga_candelabra.kicad_sch` | XCVU13P, DDR4, FMC, PCIe; **T3** memory routing, transceiver escape, clocks and power distribution. [9] [10] |
| 6. FMC SDRAM | `fmc_sdram`: `fmc_sdram.kicad_pcb` and `fmc_sdram.kicad_sch` | Dual MT48LC16M16A2 SDRAM, level shifting and JTAG; **T3** parallel-memory and connector routing. [11] |
| 7. FMC basic peripheral | `fmc_basic_peripheral`: `fmc_usb_gpio_spi_jtag.kicad_pcb` and `fmc_usb_gpio_spi_jtag.kicad_sch` | JTAG, UART, GPIO, USB and I3C; **T2** dense connector breakout and interface placement. [12] [9] |
| 8. Pmod FT Link | `pmod_ft_link`: `pmod_ft_link.kicad_pcb` and `pmod_ft_link.kicad_sch` | FT2232HL USB-to-JTAG/UART; **T2** compact debug-interface routing. Review its separate origin and license notices. [13] [13] |
| 9. Pmod microSD | `pmod_microsd`: `pmod_microsd.kicad_pcb` and `pmod_microsd.kicad_sch` | microSD and Pmod; **T2** connector placement and short interface routing. It is smaller and less complex than the carrier. [14] |

**Promising but not counted:** Machdyne Kölsch is a GateMate A1/RP2040 FPGA computer with a CERN-OHL-P-2.0 license. The available evidence identifies `pcb/v2` but does not establish both exact native filenames, so verify the pair before admitting it. [53] [53]

## University aerospace and industrial designs

These are **candidate engineering examples, not flight-qualified designs**. The university and rover boards add motor switching, sensing and constrained control layouts; the industrial and power boards add higher-current and field-interface examples.

| Board and repository | Exact pair directory and hardware license | Layers; KiCad | Subsystem and proposed value |
|---|---|---|---|
| 10. NCSU FIRM | `FIRM v2.0`: `FIRM_v2.0.kicad_pcb`, `FIRM_v2.0.kicad_sch`; LICENSE, **MIT** | Not verified; not verified | Flight inertial and rotation sensing; **T2** sensor placement and **T3** noise-aware layout. [16] [54] [17] |
| 11. NCSU Airbrakes Pi HAT | `pcb-hat`: `pcb-hat.kicad_pcb`, `pcb-hat.kicad_sch`; LICENSE, **MIT** | Not verified; not verified | 7–20 V input, up to 10 A, servo rail and sensing; **T3** power-path and transient-aware placement. [18] [19] |
| 12. NCSU Launch Relay | Root: `launch-relay.kicad_pcb`, `launch-relay.kicad_sch`; LICENSE, **MIT** | **4**; version not verified | STM32U083, BMA580, flash, optocouplers and MOSFETs; **T3** low-power sensing and relay isolation. External KiCad library rights remain to be checked. [20] [20] [55] |
| 13. NCSU Motor Encoder Decoder | Root: `motor_controller_encoder_counter.kicad_pcb`, `motor_controller_encoder_counter.kicad_sch`; LICENSE, **MIT** | Not verified; not verified | Rover-payload motor/encoder interface; **T2** counter and driver placement; **T3** motor-noise separation. [21] [21] |
| 14. Queen’s Payload Control Board, Rev3 | `Rev3`: `PayloadPcbRev3.kicad_pcb`, `PayloadPcbRev3.kicad_sch`; LICENSE, **MIT** | **4**; **7.0** | Teensy 4.1, steppers, servos and scientific-payload sensors; **T2** mixed actuator/sensor placement. Known I²C and driver-heat issues are valuable negative labels. [22] [23] [23] |
| 15. UHCL Lunar Hawks rover control | `hardware/rover_control_pcb`: `Lunar_Hawks_Rover_Control.kicad_pcb`, `Lunar_Hawks_Rover_Control.kicad_sch`; LICENSE, **MIT** | **4**; **9.0** | ESP32, CAN and safety/inhibit interfaces; **T2** hierarchical control layout and **T3** EMC review. Explicitly an engineering draft, not released for fabrication; third-party assets retain their own rights. [24] [24] [25] [56] |
| 16. PTR micro hardware | `PTR_micro_pcb`: `PTR_micro_pcb.kicad_pcb`, `PTR_micro_pcb.kicad_sch`; LICENSE, **MIT** | Not verified; **10** | Rocket/balloon electronics with power, I/O and igniter sheets; **T2** functional partitioning. Verify safety and component details before use as a reference. [26] [57] |
| 17. Dropbot rover circuit | Root: `rover-circuit.kicad_pcb`, `rover-circuit.kicad_sch`; LICENSE, **MIT** | Not verified; not verified | ESP32-C6, DWM1000 UWB, BQ25887 charger and DRV8833; **T3** battery, motor and wireless coexistence. [27] [27] |
| 18. Polaris industrial carrier | `Electrical Design/kicad`: `Polaris.kicad_pcb`, `Polaris.kicad_sch`; LICENSE, **CERN-OHL-P-2.0** | **6**; version not verified | RZ/G2L SMARC, isolated CAN-FD/RS-485, Ethernet, IO-Link and 24 V power; **T3** interface isolation and power distribution. Check the separately stated proprietary licensing option and the 24 unconnected items. [29] [28] [30] [58] |
| 19. Soleil power management | Root: `soleil.kicad_pcb`, `soleil.kicad_sch`; LICENSE, **CERN-OHL-P-2.0** | Not verified; not verified | Solar/LiPo charging, supply switchover and timed wake; **T3** low-power and power-path layout. This is an industrial-adjacent engineering example, not a national-lab design. [31] [32] |
| 20. Teklabs OBD-II dongle | `hardware`: `obd2_dongle.kicad_pcb`, `obd2_dongle.kicad_sch`; LICENSE-HARDWARE, **CERN-OHL-P-2.0** | Not verified; not verified | Bluetooth LE and CAN/CAN FD; **T3** automotive interface, protection and EMC review. OSHWA **AU000024**. Hardware, scripts, docs and datasheets have different licensing treatment. [33] [34] [59] |

### Motor-control family: three boards, one repository

The following three boards are from ziteh/moco, whose hardware notice identifies CERN-OHL-P-2.0; firmware is separately identified as MIT. Verify library and component provenance before ingestion. These are industrial-control-relevant examples, not claims of industrial qualification. [38]

| Board | Exact directory and native pair | Layers; KiCad | Training value |
|---|---|---|---|
| 21. OI401 | `hardware/moco-oi401`: `moco-oi401.kicad_pcb`, `moco-oi401.kicad_sch` | Not verified; not verified | STM32G431, DRV8316C and AS5047x; **T3** three-phase current sensing and motor-stage placement. [35] |
| 22. SC1 | `hardware/moco-sc1`: `moco-sc1.kicad_pcb`, `moco-sc1.kicad_sch` | Not verified; not verified | STSPIN32G4, dual MOSFETs, encoder and CAN; **T3** switching loops and current-sense placement. [36] |
| 23. BKD8316 | `hardware/moco-bkd8316`: `moco-bkd8316.kicad_pcb`, `moco-bkd8316.kicad_sch` | **2**; version not verified | DRV8316 motor power stage; **T2** compact two-layer power routing. [37] |

## Quarantined projects

**Quarantine is not a judgment that a project is poor engineering.** It means the specified license, deduplication or native-file requirement has not been satisfied.

| Project or group | Disposition and reason |
|---|---|
| WREN | **Exclude:** CERN-OHL-W, not the permitted P variant. [60] |
| White Rabbit Switch hardware | **Exclude:** CERN-OHL-1.2 is outside the allowlist. [61] |
| Sinara Urukul, Zotino and related boards | **Exclude the examined variants:** incompatible CERN-OHL-1.2 and/or Altium-format source rather than the required native KiCad pair. Do not generalize a license to every Sinara repository without checking it. [62] [45] [46] |
| MLC4P and OpenPCBLGR | **Exclude:** CERN-OHL-S hardware is outside the allowlist. [63] [64] |
| OrangeCrab and Fomu | **Exclude:** the examined OrangeCrab hardware uses CERN-OHL-1.2; Fomu is CC-BY-SA-4.0. [65] [66] |
| BioRec-One | **Exclude for format:** permissive hardware certification alone does not establish the required native KiCad source; the examined design is EasyEDA Pro. [67] [68] |
| OpenCTD | **Hold:** the inspected PCB directory lists KiCad boards and archives, but no directly listed `.kicad_sch` pair. Inspect archive contents and license scope before promotion. [43] |
| NASA/JPL Open-Source Rover | **Hold for license reconciliation:** the control-board pair exists and the repository has an Apache license, but its OSHWA entry identifies the hardware license as “Other.” Resolve the discrepancy before claiming a clean hardware-license pass. [69] [70] |
| DCMini, Iris-128, ACCURATE2 evaluation board, Sitina 1 | **High-priority holds:** promising research designs with permissive hardware statements, but exact PCB–schematic pairs were not established here. DCMini is research-only, not medically certified; Sitina states hardware and software licenses separately. [40] [41] [71] [42] |
| moco RD501 | **Hold:** its README states that it is based on ODrive hardware. Review upstream provenance and the task’s deduplication exclusions before including it. [44] |
| Antmicro, ProtoCentral, OreSat, Great Scott Gadgets, Marble/Zest and the other previously named exclusions | **Exclude by the requested deduplication rule**, regardless of whether an individual design otherwise has an attractive license or layout. |

## Synthesis

**Prioritize by three dimensions:** license clarity, engineering value and evidence completeness. AWI i1/i2 combine institutional origin, native pairs, explicit hardware licensing and OSHWA identifiers. Candelabra and Polaris offer the richest apparent high-speed or industrial-system examples, but demand deeper review of linked assets and design checks. Smaller motor, sensor and debug boards broaden task coverage but should not be represented as equivalent in complexity or qualification.

Before training, pin each repository to a commit; archive the exact PCB, schematic hierarchy, license and notices; inspect submodules, symbols, footprints, 3D assets and manufacturer documents separately; and extract actual copper-layer count and file-format version from each pinned board. Group related boards by repository and design lineage for train/test splitting. Preserve known defects, unconnected items and draft status as metadata rather than silently treating them as positive design labels.

**Do not market this as a 30-plus-repository clean corpus.** The remaining gap is at least **13 more distinct repositories**, plus the unresolved metadata and provenance checks on this shortlist. Seek counsel’s assessment of training and commercial weight distribution under the intended jurisdiction and release model; the source licenses and notices remain important even where model weights themselves are not distributed with the original files.

## References

1. *electronics/kicad · main · osbk / hardware-modules / i1 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/i1/-/tree/main/electronics/kicad
2. *electronics/kicad · main · osbk / hardware-modules / i2 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/i2/-/tree/main/electronics/kicad
3. *osbk / hardware-modules / i2 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/i2
4. *DE000169*. https://certification.oshwa.org/de000169.html
5. *DE000170*. https://certification.oshwa.org/de000170.html
6. *GitHub - jmears63/batgizmo-logger-kicad: Kicad files for the BatGizmo bat detector hardware. · GitHub*. https://github.com/jmears63/batgizmo-logger-kicad
7. *Externals-WL-Hardware/PCB/KiCAD at main · COSMIIC-Community/Externals-WL-Hardware · GitHub*. https://github.com/COSMIIC-Community/Externals-WL-Hardware/tree/main/PCB/KiCAD
8. *GitHub - COSMIIC-Community/Externals-WL-Hardware: CAD files for Wireless Link (PCB and enclosure) · GitHub*. https://github.com/COSMIIC-Community/Externals-WL-Hardware
9. *GitHub - chipsalliance/rocket-pcb: PCB libraries and templates for rocket-chip based FPGA/ASIC designs · GitHub*. https://github.com/chipsalliance/rocket-pcb
10. *rocket-pcb/fpga_candelabra at main · chipsalliance/rocket-pcb · GitHub*. https://github.com/chipsalliance/rocket-pcb/tree/main/fpga_candelabra
11. *rocket-pcb/fmc_sdram at main · chipsalliance/rocket-pcb · GitHub*. https://github.com/chipsalliance/rocket-pcb/tree/main/fmc_sdram
12. *rocket-pcb/fmc_basic_peripheral at main · chipsalliance/rocket-pcb · GitHub*. https://github.com/chipsalliance/rocket-pcb/tree/main/fmc_basic_peripheral
13. *rocket-pcb/pmod_ft_link at main · chipsalliance/rocket-pcb · GitHub*. https://github.com/chipsalliance/rocket-pcb/tree/main/pmod_ft_link
14. *rocket-pcb/pmod_microsd at main · chipsalliance/rocket-pcb · GitHub*. https://github.com/chipsalliance/rocket-pcb/tree/main/pmod_microsd
15. *rocket-pcb/LICENSE at main · chipsalliance/rocket-pcb · GitHub*. https://github.com/chipsalliance/rocket-pcb/blob/main/LICENSE
16. *FIRM-KiCad/FIRM v2.0 at main · NCSU-High-Powered-Rocketry-Club/FIRM-KiCad · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/FIRM-KiCad/tree/main/FIRM%20v2.0
17. *FIRM-KiCad/LICENSE at main · NCSU-High-Powered-Rocketry-Club/FIRM-KiCad · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/FIRM-KiCad/blob/main/LICENSE
18. *airbrakes-pi-hat/pcb-hat at main · NCSU-High-Powered-Rocketry-Club/airbrakes-pi-hat · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/airbrakes-pi-hat/tree/main/pcb-hat
19. *GitHub - NCSU-High-Powered-Rocketry-Club/airbrakes-pi-hat: Custom made Pi hat for use in Airbrakes · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/airbrakes-pi-hat
20. *GitHub - NCSU-High-Powered-Rocketry-Club/Launch-Relay-KiCAD: KiCAD files for the rocket launch detection relay board · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/Launch-Relay-KiCAD
21. *GitHub - NCSU-High-Powered-Rocketry-Club/Motor-Encoder-Decoder: KiCad files for the Motor Encoder Decoder PCB · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/Motor-Encoder-Decoder
22. *Payload-Control-Board/Rev3 at main · MSzalawiga/Payload-Control-Board · GitHub*. https://github.com/MSzalawiga/Payload-Control-Board/tree/main/Rev3
23. *GitHub - MSzalawiga/Payload-Control-Board: Science Payload Control Board for Queen's Space Engineering Team · GitHub*. https://github.com/MSzalawiga/Payload-Control-Board
24. *NASA-Lunabotics-UHCL-Lunar-Hawks/hardware/rover_control_pcb at main · Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks · GitHub*. https://github.com/Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks/tree/main/hardware/rover_control_pcb
25. *NASA-Lunabotics-UHCL-Lunar-Hawks/NOTICE.md at main · Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks · GitHub*. https://github.com/Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks/blob/main/NOTICE.md
26. *PTR_micro_hardware/PTR_micro_pcb at main · PTR-projects/PTR_micro_hardware · GitHub*. https://github.com/PTR-projects/PTR_micro_hardware/tree/main/PTR_micro_pcb
27. *GitHub - Project-Emerge/rover-circuit · GitHub*. https://github.com/Project-Emerge/rover-circuit
28. *GitHub - soccentric-polaris/Polaris-Hardware-Reference-Design: Hardware documentation for Polaris (Renesas RZ/G2L) · GitHub*. https://github.com/soccentric-polaris/Polaris-Hardware-Reference-Design
29. *Polaris-Hardware-Reference-Design/Electrical Design/kicad at master · soccentric-polaris/Polaris-Hardware-Reference-Design · GitHub*. https://github.com/soccentric-polaris/Polaris-Hardware-Reference-Design/tree/master/Electrical%20Design/kicad
30. *Polaris-Hardware-Reference-Design/Electrical Design at master · soccentric-polaris/Polaris-Hardware-Reference-Design · GitHub*. https://github.com/soccentric-polaris/Polaris-Hardware-Reference-Design/tree/master/Electrical%20Design
31. *GitHub - protolux-electronics/soleil_hardware: Hardware design files for Soleil, an open source power management and sleep control board for Raspberry Pi · GitHub*. https://github.com/protolux-electronics/soleil_hardware
32. *soleil_hardware/LICENSE at main · protolux-electronics/soleil_hardware · GitHub*. https://github.com/protolux-electronics/soleil_hardware/blob/main/LICENSE
33. *hw-obd2-dongle/hardware at main · teklabsdigital/hw-obd2-dongle · GitHub*. https://github.com/teklabsdigital/hw-obd2-dongle/tree/main/hardware
34. *hw-obd2-dongle/LICENSE-HARDWARE at main · teklabsdigital/hw-obd2-dongle · GitHub*. https://github.com/teklabsdigital/hw-obd2-dongle/blob/main/LICENSE-HARDWARE
35. *moco/hardware/moco-oi401 at main · ziteh/moco · GitHub*. https://github.com/ziteh/moco/tree/main/hardware/moco-oi401
36. *moco/hardware/moco-sc1 at main · ziteh/moco · GitHub*. https://github.com/ziteh/moco/tree/main/hardware/moco-sc1
37. *moco/hardware/moco-bkd8316 at main · ziteh/moco · GitHub*. https://github.com/ziteh/moco/tree/main/hardware/moco-bkd8316
38. *GitHub - ziteh/moco: PMSM/BLDC motor controller/driver PCBs*. https://github.com/ziteh/moco
39. *kolsch/LICENSE.txt at main · machdyne/kolsch · GitHub*. https://github.com/machdyne/kolsch/blob/main/LICENSE.txt
40. *GitHub - dcmini-org/dcmini-hw: dcmini hardware repository*. https://github.com/dcmini-org/dcmini-hw
41. *GitHub - openic-org/iris-128: Design files for Iris headstages. · GitHub*. https://github.com/openic-org/iris-128
42. *GitHub - CameraNexus/sitina1 · GitHub*. https://github.com/cameranexus/sitina1
43. *OpenCTD/Hardware/PCB at main · OceanographyforEveryone/OpenCTD · GitHub*. https://github.com/OceanographyforEveryone/OpenCTD/tree/master/Hardware/PCB
44. *moco/hardware/moco-rd501 at main · ziteh/moco · GitHub*. https://github.com/ziteh/moco/tree/main/hardware/moco-rd501
45. *Urukul/PCB at master · sinara-hw/Urukul · GitHub*. https://github.com/sinara-hw/Urukul/tree/master/PCB
46. *Zotino/PCB at master · sinara-hw/Zotino · GitHub*. https://github.com/sinara-hw/Zotino/tree/master/PCB
47. *osbk / hardware-modules / i1 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/i1
48. *Externals-WL-Hardware by COSMIIC-Community: open source PCB, KiCad files and BOM · HardLabs*. https://www.hardlabs.io/boards/cosmiic-community--externals-wl-hardware
49. *osbk / hardware-modules / m1 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/m1
50. *osbk / hardware-modules / m2 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/m2
51. *osbk / hardware-modules / m3 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/m3
52. *osbk / hardware-modules / c1 · GitLab*. https://gitlab.awi.de/osbk/hardware-modules/c1
53. *GitHub - machdyne/kolsch: Kölsch Computer · GitHub*. https://github.com/machdyne/kolsch
54. *GitHub - NCSU-High-Powered-Rocketry-Club/FIRM-KiCad: Full and open hardware design for FIRM · GitHub*. https://github.com/NCSU-High-Powered-Rocketry-Club/FIRM-KiCad
55. *Launch relay: KiCad PCB · PCBKit*. https://pcbkit.io/boards/NCSU-High-Powered-Rocketry-Club/Launch-Relay-KiCAD
56. *GitHub - Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks: UHCL Lunar Hawks proof-of-concept excavation rover: ROS 2, micro-ROS, MicroPython, control PCB development, CAD, and research. · GitHub*. https://github.com/Matthew-Garcia/NASA-Lunabotics-UHCL-Lunar-Hawks
57. *GitHub - PTR-projects/PTR_micro_hardware · GitHub*. https://github.com/PTR-projects/PTR_micro_hardware
58. *Polaris-Hardware-Reference-Design/LICENSE-PROPRIETARY.md at master · soccentric-polaris/Polaris-Hardware-Reference-Design · GitHub*. https://github.com/soccentric-polaris/Polaris-Hardware-Reference-Design/blob/master/LICENSE-PROPRIETARY.md
59. *AU000024*. https://certification.oshwa.org/au000024.html
60. *White Rabbit Event Node (WREN)*. https://ohwr.org/projects/wren
61. *White Rabbit Switch - Hardware*. https://ohwr.org/projects/wr-switch-hw
62. *Welcome to Sinara | (“Sinara”)*. https://sinara-hw.github.io/
63. *GitHub - nicschn93/MLC4P: Open-source design files for MLC4P device: CAD, KiCad PCB, host software, BOM and build instructions. Accompanies the HardwareX article. · GitHub*. https://github.com/nicschn93/MLC4P
64. *GitHub - spinlaboratory/OpenPCBLGR: An Open-Source Loop-Gap Resonator for X-Band EPR Spectroscopy · GitHub*. https://github.com/thorstenmaly/OpenPCBLGR
65. *orangecrab-hardware*. https://boardrepo.com/orangecrab-fpga/orangecrab-hardware
66. *Open source FPGA PCB designs — KiCad files and BOMs · HardLabs*. https://www.hardlabs.io/boards/chip/fpga
67. *CN000023*. https://certification.oshwa.org/cn000023.html
68. *GitHub - chirpyjay/BioRec-One: A DIY single-channel biopotential recorder for ECG/EMG/EEG, built with discrete components. · GitHub*. https://github.com/chirpyjay/BioRec-One
69. *open-source-rover/electrical/pcb/control_board at master · nasa-jpl/open-source-rover · GitHub*. https://github.com/nasa-jpl/open-source-rover/tree/master/electrical/pcb/control_board
70. *US002551*. https://certification.oshwa.org/us002551.html
71. *GitHub - boukabache/ACCURATE2_EvalBoard: This system is designed to facilitate ultra-low current measurements down to Femtoammeter using CERN ACCURATE 2A ASIC. · GitHub*. https://github.com/boukabache/ACCURATE2_EvalBoard
