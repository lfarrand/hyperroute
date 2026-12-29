# Permissive PCB Repositories for Commercial Model Training

## Executive Summary

- **41 distinct repositories identified**: 10 power and control, 11 analog and test, and 20 high-speed or aerospace candidates. Counts refer to repositories, not the number of boards. Their listed KiCad design files have a stated allowlisted hardware license or an applicable permissive repository license. [11] [8] [2] [6]
- **Start with documented, substantive designs**: the eight-layer battery monitor, dual-active-bridge portfolio, moteus controllers, HaasoscopePro, and FPGA/SoM carriers provide richer circuit and routing context than small breakouts. [11] [38] [17] [39] [2]
- **Hardware scope matters more than a badge**: ProtoCentral’s ADS1262 specifically places hardware under CERN-OHL-P-2.0, software under MIT, and documentation under CC-BY-SA-4.0. Do not ingest the documentation under the hardware grant. [9]
- **Availability is not proof of performance**: the Quad Power Profiler is simulated but unbuilt, has no firmware, and needs KiCad **10.99 development**, not stable KiCad 10. Treat its figures as simulated design targets. [7]
- **Do not mistake older or reciprocal hardware terms for CERN-OHL-P**: Berkeley Lab Zest uses CERN-OHL 1.2; Libre Solar BMS C1 uses CERN-OHL-W-2.0. Neither passes the specified allowlist. [40] [41]
- **Commercial weights require a separate legal assessment**: the source licenses permit broad commercial use of the covered designs; they do not explicitly adjudicate every AI-training or model-output question. Preserve notices, examine third-party assets, and review the released model and its outputs. [11] [9]

**Scope and date.** This is a discovery shortlist as of **29 December 2026**. “New” means not among the previously supplied exclusions, not necessarily newly created. A repository is counted once even if multiple boards are listed. Entries below identify a directory with native KiCad schematic and PCB sources; version, copper-layer and sheet counts are omitted when not established. A hardware-license match is a **candidate-level screening result**, not a warranty that every vendored asset or historic revision is clear. None of the user-excluded repositories is recommended.

## Licensing Gate and Selection Method

The decisive unit is the **particular design files at a particular revision**. The rows give both the repository and the path holding the design, plus the applicable hardware license and its source. A root license is used only where the project applies it to the repository or hardware and no more-specific contrary hardware grant was identified. Branch links are readable starting points, not immutable evidence: resolve them to commit hashes before ingestion.

MIT permits use, copying, modification, distribution, sublicensing and sale, subject to preservation of the copyright and permission notices in copies or substantial portions. Apache-2.0 includes copyright and patent grants and redistribution conditions; retain applicable license and NOTICE material. CERN-OHL-P-2.0 permits redistribution and modification of covered documentation and commercial manufacture under its conditions. CC-BY-4.0 requires attribution, a license link and indication of changes when applicable. These licenses are on the requested list; the precise obligations depend on the material and distribution. [42] [43] [9] [6]

**Important boundaries:** audit vendor symbols, footprints, STEP models, simulation models, firmware, documents and trademarks separately. Official KiCad library material is CC-BY-SA-4.0 with a design-use exception: using it in a design does not by itself put the design under CC-BY-SA; redistribution of the library as a collection is a different case. The BMS author expressly identifies that distinction. [44] [11]

The table license designation is not a representation that an AI model is automatically a derivative work—or that it cannot be one. Commercial training and weight redistribution should be checked with counsel for the jurisdictions, the data pipeline, any reproduced source fragments, notices, patent and attribution obligations, and model-output behavior. Quarantine any file whose provenance or license is unresolved.

## Power Conversion, Motor Control and Energy Storage

These designs span high-current conversion, isolation, battery monitoring and field-oriented motor control. They are useful for learning power-stage topology, protection, net partitioning and placement around current loops. Engineering maturity varies; neither license compliance nor a rendered PCB is evidence of electrical safety.

| # | Repository and exact design directory | Hardware license and license file | Engineering signal |
|---|---|---|---|
| 1 | https://github.com/manicpxy/dual-synchronous-buck-converter — `hardware/` | MIT — https://github.com/manicpxy/dual-synchronous-buck-converter/blob/main/LICENSE | KiCad 10 dual synchronous buck, **500 W total**, four-layer board. [12] |
| 2 | https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware — `design/` | CERN-OHL-P-2.0 — https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/main/LICENSE | 6S–16S cell monitor; eight layers, seven schematic sheets, with simulation and manufacturing context. [11] [11] |
| 3 | https://github.com/mjbots/moteus — `hw/c1/` and `hw/x1/` | Apache-2.0 — https://github.com/mjbots/moteus/blob/main/LICENSE | Brushless servo controllers; use these KiCad directories rather than assuming the older controller directory is KiCad. [17] [45] [46] |
| 4 | https://github.com/pollen-robotics/elec_Ventouse_3d — repository root | Apache-2.0 — https://github.com/pollen-robotics/elec_Ventouse_3d/blob/main/LICENSE | KiCad 7, 24 V power board for three BLDC drives. [15] |
| 5 | https://github.com/pollen-robotics/elec_Poulpe_2d — repository root | Apache-2.0 — https://github.com/pollen-robotics/elec_Poulpe_2d/blob/main/LICENSE | KiCad 7 dual-motor controller; useful as a distinct multi-axis design. [16] |
| 6 | https://github.com/sedlak477/owl-hardware — `pcb/controller/src/` | CERN-OHL-P-2.0 — https://github.com/sedlak477/owl-hardware/blob/main/LICENSE | KiCad 10 rotating measurement platform: RP2354, BLDC driver, USB hub and separate stator/sensor boards. Built v1.0.0 has documented issues; later revisions are untested. [1] [47] |
| 7 | https://github.com/ajkumar-1907/POWER-ELECTRONICS-LIB — `dual-active-bridge/` and `buck-converter/` | MIT — https://github.com/ajkumar-1907/POWER-ELECTRONICS-LIB/blob/main/LICENSE | Four-layer **400 V** dual-active bridge and two-layer buck, with topology and isolation notes. Counted as one repository. The author warns of lethal voltage and stored energy. [38] [10] |
| 8 | https://github.com/pmatecki97/linear-lab-psu-0-30v-3a — `hardware/` | CERN-OHL-P-2.0 — https://github.com/pmatecki97/linear-lab-psu-0-30v-3a/blob/main/LICENSE | KiCad 10, **0–30 V/0–3 A** linear CV/CC supply with simulation, two-layer board and reported bench verification. [48] [49] |
| 9 | https://github.com/PionixPublic/reference-hardware — `Yeti/` and `Yak/` | CERN-OHL-P-2.0 — https://github.com/PionixPublic/reference-hardware/blob/main/LICENSE | KiCad 6 EV-charging reference boards; Yeti includes three-phase charging, metering and protection. Reference hardware, not a certification claim. [50] [50] [51] [52] |
| 10 | https://github.com/ARYA-mgc/3phase-bldc-driver-pcb — repository root | MIT — https://github.com/ARYA-mgc/3phase-bldc-driver-pcb/blob/main/LICENSE | KiCad 9 three-phase BLDC/PMSM stage with DRV83055 gate driver and MOSFETs. [53] [54] |

**Use recommendation:** prioritize the BMS for hierarchy and battery-domain retrieval, the dual-active bridge for isolation reasoning, and moteus/OWL for motor-control structure. Keep declared safety limits and known errata alongside examples; do not present any design as a validated safety recipe. [11] [38] [1]

## Precision Analog and Test Equipment

The strongest instrumentation example here is the high-speed oscilloscope board; the smaller sensor boards add targeted examples of analog front ends, ADC integration and filtering. Breakouts are useful circuit fragments but should not be weighted as equivalent to complete instruments.

| # | Repository and exact design directory | Hardware license and license file | Engineering signal |
|---|---|---|---|
| 11 | https://github.com/fossasia/pslab-hardware — `schematics/`, branch `pslab-v6` | Apache-2.0 — https://github.com/fossasia/pslab-hardware/blob/pslab-v6/LICENSE | Portable multi-instrument: oscilloscope, waveform generator and programmable sources. [8] [55] |
| 12 | https://github.com/antmicro/ict-baseboard — repository root | Apache-2.0 — https://github.com/antmicro/ict-baseboard/blob/main/LICENSE | KiCad 9 in-circuit-test baseboard with ADC channels, GPIO and test-fixture interface. [24] |
| 13 | https://github.com/Protocentral/protocentral_easyemg_hardware — `hardware/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/protocentral_easyemg_hardware/blob/main/LICENSE | EMG analog front end with instrumentation amplification and filtering; not a medical-device clearance. [18] [56] |
| 14 | https://github.com/Protocentral/protocentral_easyecg_hardware — `hardware/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/protocentral_easyecg_hardware/blob/main/LICENSE | ECG-oriented instrumentation-amplifier and filter example; not a medical-device clearance. [19] [57] |
| 15 | https://github.com/Protocentral/protocentral_fdc2214_hardware — `hardware/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/protocentral_fdc2214_hardware/blob/main/LICENSE | Four-channel FDC2214 capacitive sensing and LC-tank interface. [20] [58] |
| 16 | https://github.com/Protocentral/protocentral_ads1293 — `hardware/v2/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/protocentral_ads1293/blob/main/LICENSE | Three-channel, 24-bit ECG front end and supporting circuitry. [21] [59] |
| 17 | https://github.com/Protocentral/ProtoCentral_ads1262 — `Hardware/v4/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/ProtoCentral_ads1262/blob/master/LICENSE.md | 32-bit ADC breakout. **Hardware is not MIT here**; MIT is the software grant and the documentation has separate share-alike terms. [9] [60] |
| 18 | https://github.com/Protocentral/protocentral_st1vafe3bx_hardware — `hardware/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/protocentral_st1vafe3bx_hardware/blob/main/LICENSE | Analog-front-end and motion-sensor integration. [22] [61] |
| 19 | https://github.com/Protocentral/protocentral_pulse_hardware — `hardware/` | CERN-OHL-P-2.0 — https://github.com/Protocentral/protocentral_pulse_hardware/blob/main/LICENSE | KiCad 10, six-layer pulse/optical sensor board; sensor data are not a medical diagnosis. [23] [62] |
| 20 | https://github.com/i2cjak/Quad_Power_Profiler — `boards/quad_power_profiler/` | CERN-OHL-P-2.0 — https://github.com/i2cjak/Quad_Power_Profiler/blob/main/LICENSE | Four-channel, four-layer current profiler and source; **simulated only**, with KiCad 10.99 required. Simulations cite separately licensed TI models not included in the repository. [7] [63] |
| 21 | https://github.com/drandyhaas/HaasoscopePro — `adc board/Kicad/` | MIT — https://github.com/drandyhaas/HaasoscopePro/blob/main/LICENSE | KiCad conversion of a high-speed oscilloscope ADC/FPGA board; source describes a **10-layer** original. Audit imported CAD libraries separately. [64] [65] [39] [39] |

For advisor training, retain circuit description, component values and source hierarchy together. The profiler’s author explicitly says its review documents were generated by a language model, so those reviews are not independent expert labels; separate simulated specifications from measurements. [7]

## RF, High-Speed Digital and Aerospace

The Antmicro designs below are separate repositories and boards. They are particularly valuable for DDR, PCIe, high-speed connector escape, MIPI and power distribution. Their shared publisher and design conventions also create a risk of near-duplicate patterns and misleadingly easy train/test splits. The source license for each listed Antmicro design is Apache-2.0; the linked files are the project’s own license texts.

| # | Repository and exact design directory | Hardware license and license file | Engineering signal |
|---|---|---|---|
| 22 | https://github.com/antmicro/kria-k26-devboard — repository root | Apache-2.0 — https://github.com/antmicro/kria-k26-devboard/blob/main/LICENSE | KiCad 7 K26 carrier: USB 3, Gigabit Ethernet, DisplayPort, dual four-lane MIPI and PoE/USB-PD. [2] |
| 23 | https://github.com/antmicro/kintex-410t-devboard — repository root | Apache-2.0 — https://github.com/antmicro/kintex-410t-devboard/blob/main/LICENSE | KiCad 7 Kintex-7 board with DDR3L, FMC+ and high-speed I/O. [25] [43] |
| 24 | https://github.com/antmicro/polarfire-som — repository root | Apache-2.0 — https://github.com/antmicro/polarfire-som/blob/main/LICENSE | FPGA SoM with LPDDR4, PCIe and MIPI interfaces. [26] [66] |
| 25 | https://github.com/antmicro/com-express-7-baseboard — repository root | Apache-2.0 — https://github.com/antmicro/com-express-7-baseboard/blob/main/LICENSE | COM Express carrier with SFP+ 10 GbE and PCIe/OCuLink connectivity. [27] [67] |
| 26 | https://github.com/antmicro/rdimm-ddr4-tester — repository root | Apache-2.0 — https://github.com/antmicro/rdimm-ddr4-tester/blob/main/LICENSE | FPGA-based DDR4 RDIMM test platform. It is distinct from the excluded DDR5 tester and testbed. [28] [68] |
| 27 | https://github.com/antmicro/lpddr4-test-board — repository root | Apache-2.0 — https://github.com/antmicro/lpddr4-test-board/blob/main/LICENSE | KiCad 9 experimental FPGA/LPDDR4 memory test board. [29] [69] |
| 28 | https://github.com/antmicro/lattice-nxp-osm-l-som — repository root | Apache-2.0 — https://github.com/antmicro/lattice-nxp-osm-l-som/blob/main/LICENSE | KiCad 9 FPGA and NXP processor SoM with LPDDR4 and high-speed interfaces. The repository has been renamed; follow its canonical redirect and pin the commit. [30] [70] |
| 29 | https://github.com/antmicro/dc-scm-osm-l-carrier-card — repository root | Apache-2.0 — https://github.com/antmicro/dc-scm-osm-l-carrier-card/blob/main/LICENSE | KiCad 9 OSM-L carrier, with server-management and high-speed peripheral interfaces. [31] [71] |
| 30 | https://github.com/antmicro/jetson-agx-thor-baseboard — repository root | Apache-2.0 — https://github.com/antmicro/jetson-agx-thor-baseboard/blob/main/LICENSE | KiCad 9 Thor carrier: four 4-lane CSI ports, XFI/SFP, PCIe and USB 3.2. [3] |
| 31 | https://github.com/antmicro/jetson-orin-baseboard — repository root | Apache-2.0 — https://github.com/antmicro/jetson-orin-baseboard/blob/main/LICENSE | KiCad 9 Orin carrier with MIPI, 10-Gb/s USB-C, PCIe/M.2 and PoE. This is **not** the excluded Jetson Nano baseboard. [4] |
| 32 | https://github.com/antmicro/cm4-baseboard — repository root | Apache-2.0 — https://github.com/antmicro/cm4-baseboard/blob/main/LICENSE | KiCad 9 compute-module carrier combining PCIe, Ethernet, HDMI, MIPI and power inputs. [32] [72] |
| 33 | https://github.com/antmicro/sdi-mipi-video-converter-hw — repository root | Apache-2.0 — https://github.com/antmicro/sdi-mipi-video-converter-hw/blob/main/LICENSE | KiCad 9 SDI-to-MIPI video conversion with FPGA and DDR3L. [33] [73] |
| 34 | https://github.com/antmicro/arvsom — repository root | Apache-2.0 — https://github.com/antmicro/arvsom/blob/main/LICENSE | RISC-V SoM with LPDDR4 and high-speed interfaces; explicitly in progress. [34] [74] |
| 35 | https://github.com/antmicro/snapdragon-845-baseboard — repository root | Apache-2.0 — https://github.com/antmicro/snapdragon-845-baseboard/blob/main/LICENSE | Snapdragon carrier with MIPI, USB 3.1 and PoE. [35] [75] |
| 36 | https://github.com/antmicro/thunderbolt-gpu-adapter — repository root | Apache-2.0 — https://github.com/antmicro/thunderbolt-gpu-adapter/blob/main/LICENSE | KiCad 7 Thunderbolt 3/PCIe Gen3 x4 adapter with USB-PD and DC–DC power. [5] |
| 37 | https://github.com/antmicro/signal-integrity-test-board — repository root | Apache-2.0 — https://github.com/antmicro/signal-integrity-test-board/blob/main/LICENSE | KiCad 6, four-layer controlled-impedance structures, differential lines, stubs and calibration structures; particularly useful for routing/SI examples. [36] |
| 38 | https://github.com/sukrucankilic/vmum-v6x — `hardware/` | CERN-OHL-P-2.0 — https://github.com/sukrucankilic/vmum-v6x/blob/main/LICENSE | KiCad 10 flight controller, **eight copper layers**, microvias and buried vias. Independent project; do not infer flight qualification. [14] |
| 39 | https://github.com/AlbertaSat/BIRDS-X_PCB — `BIRDS-X-PCB/` | CERN-OHL-P-2.0 — https://github.com/AlbertaSat/BIRDS-X_PCB/blob/main/LICENSE | CubeSat communications and experiment board, with telemetry and APRS digipeater context. [37] [76] |
| 40 | https://github.com/SpaceTeam/STS1_COBC_HW — repository root | CC-BY-4.0 — https://github.com/SpaceTeam/STS1_COBC_HW/blob/master/LICENSE | CubeSat communications/on-board computer, including RF, power regulation and latch-up sheets. Check linked libraries independently. [6] |
| 41 | https://github.com/mawson-rovers/hestia — `hestia-pcb/` | MIT — https://github.com/mawson-rovers/hestia/blob/main/LICENSE | KiCad 7 CubeSat payload heater and temperature-monitoring board. The project describes a mission purpose; this is not independent flight-qualification evidence. [13] [77] |

**Coverage limit:** high-speed digital and space-system sources are better represented than standalone RF transceiver or precision RF measurement boards. Do not label a PCIe carrier as an RF transceiver merely to fill that gap. Aerospace relevance likewise does not establish radiation tolerance, mission success or certification. [3] [6]

## Rejected and Unverified Licensing Traps

| Project | Decision under this request | Evidence and reason |
|---|---|---|
| https://github.com/BerkeleyLab/Zest | **Reject** | Engineering-rich ADC/DAC board, but its hardware notice is **CERN-OHL 1.2**, not CERN-OHL-P-2.0. [40] |
| https://github.com/LibreSolar/bms-c1 | **Reject** | Hardware is **CERN-OHL-W-2.0**, not the permissive variant. [41] |
| https://github.com/owntech-foundation/TWIST | **Reject** | Hardware uses **CERN-OHL-S-2.0**, outside the allowlist. [78] |
| https://github.com/llange/openinverter-hw-mainboard-mini | **Reject** | Hardware is **CC-BY-SA**, outside the requested license list. [79] |
| https://github.com/jankae/LibreVNA | **Reject** | Repository identifies **GPL-3.0**; the presence of KiCad files does not create a permissive hardware grant. [80] [81] |
| https://github.com/eez-open/modular-psu | **Reject for this filter** | The hardware license includes **TAPR OHL**, which is not in the allowlist. [82] |
| https://github.com/pulp-bio/MAGIE | **Reject** | The hardware license is **Solderpad SHL-0.51**, not the specifically allowed SHL-2.1. [83] |
| https://github.com/odriverobotics/ODriveHardware | **Not a KiCad source match** | MIT is not enough: the identified board sources are Altium, rather than the required native KiCad schematic and PCB pair. [84] |
| https://github.com/vatsalbansal123/reaction-wheel-controller-pcb | **Unverified; do not ingest** | No applicable hardware license was established from the available evidence. Public visibility is not a commercial license. [85] |

The same conservative gate excludes GPL/AGPL/LGPL, CC-BY-NC, other share-alike or reciprocal terms, missing licenses and a software-only license when no qualifying hardware grant is established. This is the user’s chosen screening policy; it is not a conclusion that every excluded license prohibits commercial use in every circumstance.

## Synthesis

| Decision dimension | Best starting sources | Limitation and control |
|---|---|---|
| Circuit and power reasoning | BMS, dual-active bridge, moteus, Pionix | Preserve voltage, isolation and errata context; expert-review any safety-critical labels. [11] [38] [50] |
| Placement, routing and congestion | Thor, K26, DDR4 tester, signal-integrity board, VMUM | Keep stackups and constraints with the native files; split by project family and publisher to reduce leakage. [3] [2] [14] |
| Precision analog and test | HaasoscopePro, PSLab, ADS1262, Quad Power Profiler | Distinguish instrument from breakout and measured from simulated results; exclude differently licensed documentation and unapproved vendor models. [39] [8] [9] [7] |
| Commercial release readiness | All rows after file-level verification | Pin revisions, archive the applicable license and notices, inventory third-party dependencies, and review model memorization and output distribution with counsel. [11] [44] |

**Recommended workflow:** first ingest the native schematic/PCB pairs and project-specific design rules from the highest-context repositories; attach license, commit, board revision, maturity and source URL as metadata. Next construct retrieval and circuit-advisor examples with explicit provenance; build placement/routing examples from matching revisions of schematic, layout and constraints. Finally, hold out entire families and publishers for evaluation, audit generated artifacts for memorized source, and clear any redistributed notices or assets. An engineering or license label is not a substitute for validating a generated PCB. [12] [7] [1]

## References

1. *GitHub - sedlak477/owl-hardware: Hardware design files and build instructions for the OWL platform · GitHub*. https://github.com/sedlak477/owl-hardware
2. *GitHub - antmicro/kria-k26-devboard: Open source AMD Xilinx Kria UltraScale+ SoM baseboard · GitHub*. https://github.com/antmicro/kria-k26-devboard
3. *GitHub - antmicro/jetson-agx-thor-baseboard: Open hardware baseboard for Nvidia Jetson Thor AGX T5000 System on Module · GitHub*. https://github.com/antmicro/jetson-agx-thor-baseboard
4. *GitHub - antmicro/jetson-orin-baseboard: Baseboard targetting the NVIDIA Jetson Orin Nano and Jetson Orin NX · GitHub*. https://github.com/antmicro/jetson-orin-baseboard
5. *GitHub - antmicro/thunderbolt-gpu-adapter · GitHub*. https://github.com/antmicro/thunderbolt-gpu-adapter
6. *GitHub - SpaceTeam/STS1_COBC_HW: HW files of COBC · GitHub*. https://github.com/SpaceTeam/STS1_COBC_HW
7. *GitHub - i2cjak/Quad_Power_Profiler: Four-channel current profiler and programmable supply, 200 nA to 1 A at 100 kSPS. KiCad board, CNC case, ngspice and heat simulations. Designed and simulated, not built yet. · GitHub*. https://github.com/i2cjak/Quad_Power_Profiler
8. *GitHub - fossasia/pslab-hardware: PSLab Hardware Design and Schematics https://pslab.io · GitHub*. https://github.com/fossasia/pslab-hardware
9. *ProtoCentral_ads1262/LICENSE.md at master · Protocentral/ProtoCentral_ads1262 · GitHub*. https://github.com/Protocentral/ProtoCentral_ads1262/blob/master/LICENSE.md
10. *GitHub - ajkumar-1907/POWER-ELECTRONICS-LIB: Open-source library of power electronics converter topologies — KiCad schematics, working principles, use cases, and design notes for DC-DC, AC-DC, DC-AC, and AC-AC converters. Free to use, modify, and build on. · GitHub*. https://github.com/ajkumar-1907/POWER-ELECTRONICS-LIB
11. *GitHub - gerhardmalberg/bms-cmu-bq79616-hardware: Open-source 6S–16S battery monitoring hardware based on TI BQ79616-Q1. Includes KiCad designs, manufacturing files, and electrical, thermal and mechanical simulation studies. · GitHub*. https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware
12. *GitHub - manicpxy/dual-synchronous-buck-converter: Automotive-grade dual synchronous buck converter (TI LM5143-Q1) in KiCad. Up to 25 V in, two independent 1-20 V outputs at 15 A / 250 W each. · GitHub*. https://github.com/manicpxy/dual-synchronous-buck-converter
13. *GitHub - mawson-rovers/hestia: Hestia is a space-ready heater & temperature measurement system developed by Mawson Rovers in Sydney. Its first mission will demonstrate a novel UTS heatsink design, aboard the Waratah Seed cubesat mission. It is due to launch on a SpaceX rocket in July 2024. · GitHub*. https://github.com/mawson-rovers/hestia
14. *GitHub - sukrucankilic/vmum-v6x: Pixhawk FMUv6X and PX4 compatible flight/vehicle controller module for aerial (UAV), surface (USV) and ground (UGV) vehicles. It plugs into a Pixhawk Autopilot Bus (PAB) baseboard. · GitHub*. https://github.com/sukrucankilic/vmum-v6x
15. *GitHub - pollen-robotics/elec_Ventouse_3d: Power board for 3 BLDC motors. Paired with elec_Poulpe_3d · GitHub*. https://github.com/pollen-robotics/elec_Ventouse_3d
16. *GitHub - pollen-robotics/elec_Poulpe_2d: Dual Motor Control Board for Reachy 2 · GitHub*. https://github.com/pollen-robotics/elec_Poulpe_2d
17. *GitHub - mjbots/moteus: Brushless DC motor controller · GitHub*. https://github.com/mjbots/moteus
18. *GitHub - Protocentral/protocentral_easyemg_hardware: Protocentral easyEMG surface EMG breakout: hardware design files (CERN-OHL-P v2) · GitHub*. https://github.com/Protocentral/protocentral_easyemg_hardware
19. *GitHub - Protocentral/protocentral_easyecg_hardware: Protocentral easyECG single-lead ECG breakout: hardware design files (CERN-OHL-P v2) · GitHub*. https://github.com/Protocentral/protocentral_easyecg_hardware
20. *GitHub - Protocentral/protocentral_fdc2214_hardware: KiCad hardware design files for the ProtoCentral FDC2214 4-channel capacitance-to-digital converter breakout (CERN-OHL-P v2). · GitHub*. https://github.com/Protocentral/protocentral_fdc2214_hardware
21. *GitHub - Protocentral/protocentral_ads1293: This breakout board for the TI ADS1293 Analog front-end IC comes with with three High-Resolution Digital ECG Channels With Simultaneous PACE Output. · GitHub*. https://github.com/Protocentral/protocentral_ads1293
22. *GitHub - Protocentral/protocentral_st1vafe3bx_hardware: KiCad hardware design files for the ProtoCentral ST1VAFE3BX biopotential AFE + 3-axis accelerometer breakout (CERN-OHL-P v2). · GitHub*. https://github.com/Protocentral/protocentral_st1vafe3bx_hardware
23. *GitHub - Protocentral/protocentral_pulse_hardware: Open-source hardware design files for the ProtoCentral Pulse MAX30102 pulse-oximetry breakout · GitHub*. https://github.com/Protocentral/protocentral_pulse_hardware
24. *GitHub - antmicro/ict-baseboard: PCB design for implementing In-Circuit Testing of other PCBs via an USB-enabled host · GitHub*. https://github.com/antmicro/ict-baseboard
25. *GitHub - antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard
26. *GitHub - antmicro/polarfire-som: System on Module based on Microchip PolarFire MPFS250T SoC · GitHub*. https://github.com/antmicro/polarfire-som
27. *GitHub - antmicro/com-express-7-baseboard · GitHub*. https://github.com/antmicro/com-express-7-baseboard
28. *GitHub - antmicro/rdimm-ddr4-tester: Experimental platform built around Xilinx Kintex-7 FPGA for development and customization of RAM controllers supporting RDIMM DDR4 RAM modules used in data centers. · GitHub*. https://github.com/antmicro/rdimm-ddr4-tester
29. *GitHub - antmicro/lpddr4-test-board: Experimental development board interfacing Xilinx Kintex-7 FPGA with LPDDR4 SDRAM · GitHub*. https://github.com/antmicro/lpddr4-test-board
30. *GitHub - antmicro/osm-l-bmc-som: System on Module in OSM-L form factor · GitHub*. https://github.com/antmicro/lattice-nxp-osm-l-som
31. *GitHub - antmicro/dc-scm-osm-l-carrier-card: DC-SCM Card supporting OSM-L System on Modules · GitHub*. https://github.com/antmicro/dc-scm-osm-l-carrier-card
32. *GitHub - antmicro/cm4-baseboard: Experimental baseboard supporting System on Modules with Raspberry Pi CM4/CM5 pinout · GitHub*. https://github.com/antmicro/cm4-baseboard
33. *GitHub - antmicro/sdi-mipi-video-converter-hw: Video converter based on Lattice CrossLink-NX · GitHub*. https://github.com/antmicro/sdi-mipi-video-converter-hw
34. *GitHub - antmicro/arvsom: System on Module based on StarFive 71x0 SoC. · GitHub*. https://github.com/antmicro/arvsom
35. *GitHub - antmicro/snapdragon-845-baseboard: https://antmicro.com/blog/2022/04/open-source-snapdragon-845-baseboard/ · GitHub*. https://github.com/antmicro/snapdragon-845-baseboard
36. *GitHub - antmicro/signal-integrity-test-board · GitHub*. https://github.com/antmicro/signal-integrity-test-board
37. *GitHub - AlbertaSat/BIRDS-X_PCB: Repository for the PCB design for the BIRDS-X project · GitHub*. https://github.com/AlbertaSat/BIRDS-X_PCB
38. *POWER-ELECTRONICS-LIB/dual-active-bridge at main · ajkumar-1907/POWER-ELECTRONICS-LIB · GitHub*. https://github.com/ajkumar-1907/POWER-ELECTRONICS-LIB/tree/main/dual-active-bridge
39. *HaasoscopePro/adc board at main · drandyhaas/HaasoscopePro · GitHub*. https://github.com/drandyhaas/HaasoscopePro/tree/main/adc%20board
40. *GitHub - BerkeleyLab/Zest: Zest is a FMC mezzanine board with 8 ADC channels and 2 DACs · GitHub*. https://github.com/BerkeleyLab/Zest
41. *GitHub - LibreSolar/bms-c1: 16s / 100A Battery Management System · GitHub*. https://github.com/LibreSolar/bms-c1
42. *dual-synchronous-buck-converter/LICENSE at main · manicpxy/dual-synchronous-buck-converter · GitHub*. https://github.com/manicpxy/dual-synchronous-buck-converter/blob/main/LICENSE
43. *kintex-410t-devboard/LICENSE at main · antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard/blob/main/LICENSE
44. *Libraries License*. https://www.kicad.org/libraries/license
45. *moteus/hw/x1 at main · mjbots/moteus · GitHub*. https://github.com/mjbots/moteus/tree/main/hw/x1
46. *moteus/hw/c1 at main · mjbots/moteus · GitHub*. https://github.com/mjbots/moteus/tree/main/hw/c1
47. *owl-hardware/pcb/controller/src at main · sedlak477/owl-hardware · GitHub*. https://github.com/sedlak477/owl-hardware/tree/main/pcb/controller/src
48. *GitHub - pmatecki97/linear-lab-psu-0-30v-3a: 0-30V / 0-3A Linear Laboratory Power Supply (CV/CC) — KiCad 10 PCB (Rev 1.1), LTspice simulations, analytical BOM & bench verification. · GitHub*. https://github.com/pmatecki97/linear-lab-psu-0-30v-3a
49. *linear-lab-psu-0-30v-3a/hardware at main · pmatecki97/linear-lab-psu-0-30v-3a · GitHub*. https://github.com/pmatecki97/linear-lab-psu-0-30v-3a/tree/main/hardware
50. *GitHub - PionixPublic/reference-hardware: BelayBox reference hardware · GitHub*. https://github.com/PionixPublic/reference-hardware
51. *reference-hardware/Yeti at main · PionixPublic/reference-hardware · GitHub*. https://github.com/PionixPublic/reference-hardware/tree/main/Yeti
52. *reference-hardware/Yak at main · PionixPublic/reference-hardware · GitHub*. https://github.com/PionixPublic/reference-hardware/tree/main/Yak
53. *GitHub - ARYA-mgc/3phase-bldc-driver-pcb: Open-source KiCad hardware design for a three-phase BLDC/PMSM motor driver. Built around the Texas Instruments DRV83055PHPR gate driver IC with integrated current shunt amplifiers and Toshiba XPQR3004PB N-Channel MOSFETs as the power stage. Includes complete schematics, custom symbol and footprint libraries, and PCB layout. · GitHub*. https://github.com/ARYA-mgc/3phase-bldc-driver-pcb
54. *3phase-bldc-driver-pcb/LICENSE at main · ARYA-mgc/3phase-bldc-driver-pcb · GitHub*. https://github.com/ARYA-mgc/3phase-bldc-driver-pcb/blob/main/LICENSE
55. *pslab-hardware/schematics at pslab-v6 · fossasia/pslab-hardware · GitHub*. https://github.com/fossasia/pslab-hardware/tree/pslab-v6/schematics
56. *protocentral_easyemg_hardware/hardware at main · Protocentral/protocentral_easyemg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyemg_hardware/tree/main/hardware
57. *protocentral_easyecg_hardware/hardware at main · Protocentral/protocentral_easyecg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyecg_hardware/tree/main/hardware
58. *protocentral_fdc2214_hardware/hardware at main · Protocentral/protocentral_fdc2214_hardware · GitHub*. https://github.com/Protocentral/protocentral_fdc2214_hardware/tree/main/hardware
59. *protocentral_ads1293/hardware/v2 at main · Protocentral/protocentral_ads1293 · GitHub*. https://github.com/Protocentral/protocentral_ads1293/tree/main/hardware/v2
60. *ProtoCentral_ads1262/Hardware/v4 at master · Protocentral/ProtoCentral_ads1262 · GitHub*. https://github.com/Protocentral/ProtoCentral_ads1262/tree/master/Hardware/v4
61. *protocentral_st1vafe3bx_hardware/hardware at main · Protocentral/protocentral_st1vafe3bx_hardware · GitHub*. https://github.com/Protocentral/protocentral_st1vafe3bx_hardware/tree/main/hardware
62. *protocentral_pulse_hardware/hardware at main · Protocentral/protocentral_pulse_hardware · GitHub*. https://github.com/Protocentral/protocentral_pulse_hardware/tree/main/hardware
63. *Quad_Power_Profiler/LICENSE at main · i2cjak/Quad_Power_Profiler · GitHub*. https://github.com/i2cjak/Quad_Power_Profiler/blob/main/LICENSE
64. *HaasoscopePro/adc board/Kicad at main · drandyhaas/HaasoscopePro · GitHub*. https://github.com/drandyhaas/HaasoscopePro/tree/main/adc%20board/Kicad
65. *HaasoscopePro/LICENSE at main · drandyhaas/HaasoscopePro · GitHub*. https://github.com/drandyhaas/HaasoscopePro/blob/main/LICENSE
66. *polarfire-som/LICENSE at main · antmicro/polarfire-som · GitHub*. https://github.com/antmicro/polarfire-som/blob/main/LICENSE
67. *com-express-7-baseboard/LICENSE at main · antmicro/com-express-7-baseboard · GitHub*. https://github.com/antmicro/com-express-7-baseboard/blob/main/LICENSE
68. *rdimm-ddr4-tester/LICENSE at main · antmicro/rdimm-ddr4-tester · GitHub*. https://github.com/antmicro/rdimm-ddr4-tester/blob/main/LICENSE
69. *lpddr4-test-board/LICENSE at main · antmicro/lpddr4-test-board · GitHub*. https://github.com/antmicro/lpddr4-test-board/blob/main/LICENSE
70. *osm-l-bmc-som/LICENSE at main · antmicro/osm-l-bmc-som · GitHub*. https://github.com/antmicro/lattice-nxp-osm-l-som/blob/main/LICENSE
71. *dc-scm-osm-l-carrier-card/LICENSE at main · antmicro/dc-scm-osm-l-carrier-card · GitHub*. https://github.com/antmicro/dc-scm-osm-l-carrier-card/blob/main/LICENSE
72. *cm4-baseboard/LICENSE at main · antmicro/cm4-baseboard · GitHub*. https://github.com/antmicro/cm4-baseboard/blob/main/LICENSE
73. *sdi-mipi-video-converter-hw/LICENSE at main · antmicro/sdi-mipi-video-converter-hw · GitHub*. https://github.com/antmicro/sdi-mipi-video-converter-hw/blob/main/LICENSE
74. *arvsom/LICENSE at main · antmicro/arvsom · GitHub*. https://github.com/antmicro/arvsom/blob/main/LICENSE
75. *snapdragon-845-baseboard/LICENSE at main · antmicro/snapdragon-845-baseboard · GitHub*. https://github.com/antmicro/snapdragon-845-baseboard/blob/main/LICENSE
76. *BIRDS-X_PCB/BIRDS-X-PCB at main · AlbertaSat/BIRDS-X_PCB · GitHub*. https://github.com/AlbertaSat/BIRDS-X_PCB/tree/main/BIRDS-X-PCB
77. *hestia/hestia-pcb at main · mawson-rovers/hestia · GitHub*. https://github.com/mawson-rovers/hestia/tree/main/hestia-pcb
78. *GitHub - owntech-foundation/TWIST: Repository holding all KiCad files for the OwnTech's TWIST reprogrammable 300W power converter · GitHub*. https://github.com/owntech-foundation/TWIST
79. *GitHub - llange/openinverter-hw-mainboard-mini: KiCad schematics and board for J. Huebner and openinverter.org inverter - main board mini · GitHub*. https://github.com/llange/openinverter-hw-mainboard-mini
80. *GitHub - jankae/LibreVNA: 100kHz to 6GHz 2 port USB based VNA · GitHub*. https://github.com/jankae/LibreVNA
81. *LibreVNA/Hardware at master · jankae/LibreVNA · GitHub*. https://github.com/jankae/LibreVNA/tree/master/Hardware
82. *modular-psu/LICENSE.TXT at master · eez-open/modular-psu · GitHub*. https://github.com/eez-open/modular-psu/blob/master/LICENSE.TXT
83. *GitHub - pulp-bio/MAGIE · GitHub*. https://github.com/pulp-bio/MAGIE
84. *GitHub - odriverobotics/ODriveHardware: High performance motor control · GitHub*. https://github.com/odriverobotics/ODriveHardware
85. *GitHub - vatsalbansal123/reaction-wheel-controller-pcb: Open-source FOC motor controller PCB for a reaction wheel — STM32G431 + DRV8311H driving a BLDC motor, with CAN bus interface. Designed in KiCad. · GitHub*. https://github.com/vatsalbansal123/reaction-wheel-controller-pcb
