# KiCad Hardware Families for Training Research

## Executive Summary

- **Research leads, not legal clearance:** The table retains **36 repository-level candidates** with a matching editable schematic and PCB listing and an inspected permissive hardware licence text. Each proposed subset remains subject to file-level rights and provenance review. [1] [4] [6]
- **Power and instrumentation:** The collection includes battery management, switch-mode and linear power, precision acquisition and biosensing; stronger documentation does not establish electrical safety or training rights. [94]
- **Independent families, not independent owners:** Each repository is counted at most once; several distinct sensor projects share an owner, and related easyECG/easyEMG circuits should be deduplicated after content comparison.
- **Mixed rights matter:** Iris explicitly identifies vendor files with restrictions; suma identifies GPL and CC-BY-SA material. Exclude those files and examine whether restricted content is embedded in otherwise permissive designs. [95] [92]
- **Incomplete component provenance:** LoadShed explicitly flags uncertainty about imported parts; BMS provides unusually detailed third-party notices. Neither a repository-level licence nor OSHWA certification clears embedded assets automatically. [13] [96]
- **Useful fix history:** The laboratory PSU documents actual hardware changes from Rev 1.0 to 1.1, as well as current ERC/DRC results; those are different forms of evidence. [94]

## Candidate hardware families

Each path below is relative to the linked repository. The two explicitly named files are the initial **candidate hardware subset**, not a statement that their embedded symbols, footprints, models or copied circuits are cleared. Licence links go to the project’s primary licence text. KiCad versions are shown where the selected schematic header establishes them; otherwise the version remains to be checked. Revision and maturity are reported where available. Specifications are author claims. The per-row citations connect the file listing and licence text; repository links lead to the primary README.

| # | Owner / repository | Domain and useful specification | Editable PCB and schematic examples | Hardware licence; limitations and provenance |
|---:|---|---|---|---|
| 1 | gerhardmalberg/bms-cmu-bq79616-hardware | 6S–16S BMS cell monitor; BQ79616-Q1 | `design/battery_management_system_cell_monitoring_unit.kicad_pcb` and `design/battery_management_system_cell_monitoring_unit.kicad_sch` | CERN-OHL-P-2.0; Rev 0.1; review bundled library provenance and stock KiCad terms. KiCad 10.0. [1] [2] [3] |
| 2 | devjamescollier/Dual-Channel_Embedded_Power_Supply_Board | Dual TPS54331 5 V/3.3 V buck rails | `Hardware/KiCad_Files/Dual-Channel_Embedded_Power_Control.kicad_pcb` and `Hardware/KiCad_Files/Dual-Channel_Embedded_Power_Control.kicad_sch` | CERN-OHL-P-2.0; Hardware design and rules only; inspect component-library rights. [4] [5] |
| 3 | pmatecki97/linear-lab-psu-0-30v-3a | 0–30 V, 0–3 A CV/CC linear bench supply | `hardware/Zasilacz_laboratoryjny.kicad_pcb` and `hardware/Zasilacz_laboratoryjny.kicad_sch` | CERN-OHL-P-2.0; Rev 1.1; bench measurements and documented Rev 1.0 fixes. [6] [7] |
| 4 | logic-punch/ac-dc-5v-converter | 100–240 VAC to 5 V / 1 A power supply | `ac-dc-5v-converter.kicad_pcb` and `ac-dc-5v-converter.kicad_sch` | CERN-OHL-P-2.0; Mains isolation and safety require independent engineering review. KiCad 8.0. [8] [9] [10] |
| 5 | jvedder/Biploar-power-supply-KiCAD | Transformer-fed ±15 V linear supply | `Bipolar power supply.kicad_pcb` and `Bipolar power supply.kicad_sch` | CERN-OHL-P-2.0; Owner warns that design is not verified. [11] [12] |
| 6 | DJM0/LoadShed | 12–32 V power distribution, 12 V buck and MOSFET switches | `hardware/loadshed.kicad_pcb` and `hardware/loadshed.kicad_sch` | CERN-OHL-P-2.0; Exclude JLCImport assets; embedded copies still need investigation. [13] [14] |
| 7 | flisboac/kicad-usb-pd-power-manager | USB-C PD, charger and buck–boost power management | `toy-usb-pd-power-manager.kicad_pcb` and `toy-usb-pd-power-manager.kicad_sch` | CERN-OHL-P-2.0; Unfinished; external submodule rights and any embedded assets are unresolved. [15] [16] |
| 8 | Protocentral/protocentral_fdc2214_hardware | FDC2214 four-channel capacitance-to-digital sensor | `hardware/brk_fdc2214_v2.kicad_pcb` and `hardware/brk_fdc2214_v2.kicad_sch` | CERN-OHL-P-2.0; Current breakout; exclude third-party libraries or assets until reviewed. KiCad 10.0. [17] [18] [19] |
| 9 | Protocentral/protocentral_tmf8829_hardware | TMF8829 time-of-flight range sensor | `hardware/brk_tmf8829.kicad_pcb` and `hardware/brk_tmf8829.kicad_sch` | CERN-OHL-P-2.0; Optical sensing breakout; third-party asset review pending. KiCad 10.0. [20] [21] [22] |
| 10 | Protocentral/protocentral_pulse_hardware | MAX30102 optical pulse/PPG sensor | `hardware/pc_pulse_v4.kicad_pcb` and `hardware/pc_pulse_v4.kicad_sch` | CERN-OHL-P-2.0; Hardware v4; not a medical-device claim. KiCad 10.0. [23] [24] [25] |
| 11 | Protocentral/protocentral_easyemg_hardware | Instrumented surface-EMG analog front end | `hardware/easyEMG_v2.kicad_pcb` and `hardware/easyEMG_v2.kicad_sch` | CERN-OHL-P-2.0; Research use; related ProtoCentral designs may share circuits. KiCad 10.0. [26] [27] [28] |
| 12 | Protocentral/protocentral_easyecg_hardware | Instrumented ECG analog front end | `hardware/easyECG.kicad_pcb` and `hardware/easyECG.kicad_sch` | CERN-OHL-P-2.0; Research use; do not assume independence from the easyEMG design. [29] [30] |
| 13 | Protocentral/protocentral_ads1293 | Three-channel 24-bit ECG analog front end | `hardware/v2/pc_ads1293_brk_v2.kicad_pcb` and `hardware/v2/pc_ads1293_brk_v2.kicad_sch` | CERN-OHL-P-2.0; v2 hardware only; exclude separately licensed documentation. KiCad 10.0. [31] [32] [33] |
| 14 | siliconwitchery/s1-ecg-demo | AD8233 ECG demonstration kit | `kicad-proj/s1-ecg-demo.kicad_pcb` and `kicad-proj/s1-ecg-demo.kicad_sch` | CERN-OHL-P-2.0; KiCad 6-era design; submodule and library rights require review. [34] [35] |
| 15 | boukabache/ACCURATE2_EvalBoard | CERN ACCURATE 2A femtoampere measurement evaluation | `hardware_source/accurate2_eval.kicad_pcb` and `hardware_source/accurate2_eval.kicad_sch` | CERN-OHL-P-2.0; Hardware only; exclude GPL software and gateware. KiCad 8.99. [36] [37] [38] |
| 16 | NohPei/GeoMCU | Geophone acquisition, programmable-gain AFE and MCU | `GeoMCU.kicad_pcb` and `GeoMCU.kicad_sch` | CERN-OHL-P-2.0; University-linked; examine third-party notices and libraries. [39] [40] |
| 17 | openic-org/iris-128 | 128-channel neural measurement headstage | `iris-128b/pcb/iris-128b/iris-128b.kicad_pcb` and `iris-128b/pcb/iris-128b/iris-128b.kicad_sch` | CERN-OHL-P-2.0; Only project-authored hardware; exclude vendor CAD, and audit embedded parts. [41] [42] |
| 18 | jmears63/batgizmo-logger-kicad | Ultrasonic bat detector/data logger | `BatGizmo-logger.kicad_pcb` and `BatGizmo-logger.kicad_sch` | CERN-OHL-P-2.0; KiCad 8 project; check library and microphone model provenance. [43] [44] |
| 19 | labdvm/Phenix-1255-HW | SX1255 400–510 MHz RF shield | `FRDM-SX1255/FRDM-SX1255-V2.kicad_pcb` and `FRDM-SX1255/FRDM-SX1255-V2.kicad_sch` | CERN-OHL-P-2.0; V2/V2 Plus are one family; review any vendor component assets. [45] [46] |
| 20 | gallicchio/BenchRF | 10 MHz–6 GHz RF switch matrix | `hardware/BenchRF.kicad_pcb` and `hardware/BenchRF.kicad_sch` | CERN-OHL-P-2.0; Design only, not yet built or measured; inspect RF libraries. KiCad 10.0. [47] [48] [49] |
| 21 | mitmedialab/generic-pan-tilt-pcb | Motor and home-sensor boards for pan–tilt | `generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb.kicad_pcb` and `generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb.kicad_sch` | CERN-OHL-P-2.0; MIT Media Lab; some 3D models are absent or restricted. KiCad 8.0. [50] [51] [52] |
| 22 | sedlak477/owl-hardware | Brushless-motor measurement and control platform | `pcb/controller/src/OWL - Rotor v2.kicad_pcb` and `pcb/controller/src/OWL - Rotor v2.kicad_sch` | CERN-OHL-P-2.0; v1.0 built; later corrections and board revision need separate verification. KiCad 10.0. [53] [54] [55] |
| 23 | id8-engineering/seven-hardware | nRF9151 LTE-M/NB-IoT and GNSS | `kicad/seven.kicad_pcb` and `kicad/seven.kicad_sch` | CERN-OHL-P-2.0; OSHWA SE000031; inspect 3D models and symbol/footprint libraries. KiCad 10.0. [56] [57] [58] |
| 24 | theta-machines/DEV-G2-NANO | MCU/IMU and motion-control development board | `kicad/DEV-G2-NANO.kicad_pcb` and `kicad/DEV-G2-NANO.kicad_sch` | CERN-OHL-P-2.0; Hardware subset; audit project libraries and models. KiCad 10.0. [59] [60] [61] |
| 25 | golioth/elixir-hw | Cellular/Wi-Fi/BLE/GPS development board | `elixir.kicad_pcb` and `elixir.kicad_sch` | CERN-OHL-P-2.0; Open hardware project; certification not established; check third-party assets. [62] [63] |
| 26 | darshg321/Icey | iCE40-UP5K FPGA learning board | `PCB/Icey.kicad_pcb` and `PCB/Icey.kicad_sch` | CERN-OHL-P-2.0; OSHWA CA000078; inspect submodules and FPGA vendor materials. KiCad 9.0. [64] [65] [66] |
| 27 | devjamescollier/ESP-32_Based_Avionics_and_Telemetry_Board | ESP32 avionics, sensor fusion and telemetry | `Hardware/KiCad_Files/ESP-32_Based_Avionics_Telemetry_Board.kicad_pcb` and `Hardware/KiCad_Files/ESP-32_Based_Avionics_Telemetry_Board.kicad_sch` | CERN-OHL-P-2.0; Hardware only; verification artifacts are present, but review results. [67] [68] |
| 28 | Mehdi-Ldj/usb-can-rs485-dongle | Isolated USB-C to CAN and RS-485 | `hardware/rev-a/CAN485-dongle.kicad_pcb` and `hardware/rev-a/CAN485-dongle.kicad_sch` | CERN-OHL-P-2.0; Rev A; portfolio/design-only, with DRC and fabrication still to verify. KiCad 10.0. [69] [70] [71] |
| 29 | PionixPublic/cb-eval-board | EV charging evaluation, CAN/RS-485/USB-C | `cb-eval-board/cb-eval-board.kicad_pcb` and `cb-eval-board/cb-eval-board.kicad_sch` | CERN-OHL-P-2.0; Evaluation board; exclude module/vendor IP and verify component rights. [72] [73] |
| 30 | Mage-Control-Systems-Ltd/CANBOB | USB/SPI CAN breakout using MCP2515 | `hardware/PCB/CANBOB (MAGE-CANBOB-003).kicad_pcb` and `hardware/PCB/CANBOB (MAGE-CANBOB-003).kicad_sch` | CERN-OHL-P-2.0; OSHWA UK000085; hardware only, excluding differently licensed documentation. [74] [75] |
| 31 | Nicolai-Electronics/tanmatsu-addon-catt-can | CAN/RS-485 addon | `catt_can.kicad_pcb` and `catt_can.kicad_sch` | CERN-OHL-P-2.0; Hardware subset; review dependencies and connectors. KiCad 9.0. [76] [77] [78] |
| 32 | YamamotoWorksDev/AK4619_Module | 192 kHz, four-in/four-out audio codec | `AK4619_Module/AK4619_Module.kicad_pcb` and `AK4619_Module/AK4619_Module.kicad_sch` | CERN-OHL-P-2.0; Hardware design only; audit third-party libraries. KiCad 9.0. [79] [80] [81] |
| 33 | YamamotoWorksDev/TAD5142_Module | 192 kHz stereo headphone DAC | `TAD5142_Module/TAD5142_Module.kicad_pcb` and `TAD5142_Module/TAD5142_Module.kicad_sch` | CERN-OHL-P-2.0; Hardware design only; audit third-party libraries. KiCad 9.0. [82] [83] [84] |
| 34 | pedalboard/pedalboard-hw | Audio/MIDI processing mainboard | `pedalboard-hw.kicad_pcb` and `pedalboard-hw.kicad_sch` | CERN-OHL-P-2.0; OSHWA CH000023; hardware only, excluding GPL material. KiCad 10.0. [85] [86] [87] |
| 35 | luminationlabs/Sonatino | ESP32-S3 audio development board with ADC/DAC | `kicad_project/Sonatino.kicad_pcb` and `kicad_project/Sonatino.kicad_sch` | CERN-OHL-P-2.0; OSHWA US002724; exclude branding and separately licensed documentation. KiCad 9.0. [88] [89] [90] |
| 36 | piruetasxyz/suma | Eurorack audio mixer | `hardware/suma-v-0-rev-b/suma-v-0-rev-b.kicad_pcb` and `hardware/suma-v-0-rev-b/suma-v-0-rev-b.kicad_sch` | CERN-OHL-P-2.0; OSHWA CL000016; exclude GPL 3D model and CC-BY-SA panel and documentation. KiCad 10.0. [91] [92] [93] |

## Rights, exclusions and unresolved provenance

**Treat the table as a shortlist, not a redistribution manifest.** CERN-OHL-P is the project-level hardware grant identified for the rows; read the actual linked text and any more-specific notices at the pinned revision. In particular, licences on firmware, documentation, artwork or a repository as a whole do not automatically establish rights in every embedded footprint or schematic symbol. Keep the copyright and licence notices required by each applicable grant.

**Iris:** the project notice identifies proprietary vendor material that must not be treated as freely redistributable; omit those files and inspect the selected design for embedded copies. **suma:** exclude its separately licensed panel/documentation and GPL third-party 3D model, and review its additional third-party assets. **LoadShed:** exclude the unclear JLC/EasyEDA-derived libraries, while recognizing that embedded copies in the design still need resolution. **ACCURATE2:** the hardware/software split means the hardware grant does not authorize inclusion of its GPL software or gateware. [95] [92] [13] [97]

**Hold separately rather than count as cleared:** MIT texts worded as grants for “software” need explicit hardware-scope confirmation for OpenBMS, 30 W PD Power Bank, battery smart charger, and Smart Multi-Cell BMS. Safecast bGeigieScint states CC0 for hardware, but the primary licence text was not confirmed. A software grant or certification by itself is not hardware clearance.

No reciprocal CERN-OHL-W/S, GPL-only, CC-BY-SA-only, noncommercial or known restrictive upstream material is offered as a permissive hardware subset. Where a permissive project mixes such material with its own hardware, the row identifies the exclusion but does not prove the remaining files are clean. No claim is made that these licences alone resolve training, model-weight redistribution, database terms, patents, trademarks, or jurisdiction-specific questions.

## Verification and fix histories

**A documented hardware change is stronger evidence than a current zero-error screenshot.** The 0–30 V supply’s author says Rev 1.0 bench defects were patched and fixed in Rev 1.1: an overheating L7812 was replaced by headers for an external XL7015 buck, R11 changed from 56 kΩ to 10 kΩ, control-loop traces and C2 routing were corrected, and Q3 moved to an external heatsink connection. The same project reports bench measurements and zero ERC/DRC errors, but the errata are hardware fixes, not claimed ERC/DRC fix history. [94]

Other candidates include stated verification artifacts, present-day checks or known limitations, but these should not be represented as historical ERC/DRC fixes without a commit, issue or report showing the before-and-after change. Design-only status is especially important for RF switch matrices and the isolated bus dongle: a plausible layout is not evidence of measurement, safety, or manufacturability. For mains supplies, BMS and medical-adjacent instrumentation, independent safety analysis is essential.

## Synthesis

For a training pilot, start with documented, project-authored hardware and strong provenance, especially the BMS monitor and the laboratory PSU; add the CERN-related precision board, university-linked motor and sensing projects, and OSHWA-identified FPGA and audio boards for domain diversity. Balance **coverage** against **rights certainty** and **physical maturity**: the RF and interface designs add valuable variety but some are unbuilt, while mixed-asset projects require narrower subsets.

Pin an immutable commit for each accepted source; record licence text and nested notices, inspect every selected file and embedded library object, remove vendor models and differently licensed content, verify dataset or hosting terms, then run the appropriate KiCad-version ERC/DRC and record results without equating them with prior fix history. Resolve uncertain grants before any commercial offline training or redistribution of weights. GaN, PFC, flyback and PoE remain coverage gaps in this shortlist rather than categories to fill with unverified or reciprocal-licensed projects.

## References

1. *bms-cmu-bq79616-hardware/design at main · gerhardmalberg/bms-cmu-bq79616-hardware · GitHub*. https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/tree/main/design
2. *bms-cmu-bq79616-hardware/LICENSE at main · gerhardmalberg/bms-cmu-bq79616-hardware · GitHub*. https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/main/LICENSE
3. *bms-cmu-bq79616-hardware/design/battery_management_system_cell_monitoring_unit.kicad_sch at main · gerhardmalberg/bms-cmu-bq79616-hardware · GitHub*. https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/main/design/battery_management_system_cell_monitoring_unit.kicad_sch
4. *Dual-Channel_Embedded_Power_Supply_Board/Hardware/KiCad_Files at main · devjamescollier/Dual-Channel_Embedded_Power_Supply_Board · GitHub*. https://github.com/devjamescollier/Dual-Channel_Embedded_Power_Supply_Board/tree/main/Hardware/KiCad_Files
5. *Dual-Channel_Embedded_Power_Supply_Board/LICENSE at main · devjamescollier/Dual-Channel_Embedded_Power_Supply_Board · GitHub*. https://github.com/devjamescollier/Dual-Channel_Embedded_Power_Supply_Board/blob/main/LICENSE
6. *linear-lab-psu-0-30v-3a/hardware at main · pmatecki97/linear-lab-psu-0-30v-3a · GitHub*. https://github.com/pmatecki97/linear-lab-psu-0-30v-3a/tree/main/hardware
7. *linear-lab-psu-0-30v-3a/LICENSE at main · pmatecki97/linear-lab-psu-0-30v-3a · GitHub*. https://github.com/pmatecki97/linear-lab-psu-0-30v-3a/blob/main/LICENSE
8. *GitHub - Logic-Punch/ac-dc-5v-converter · GitHub*. https://github.com/logic-punch/ac-dc-5v-converter
9. *ac-dc-5v-converter/LICENSE at main · Logic-Punch/ac-dc-5v-converter · GitHub*. https://github.com/logic-punch/ac-dc-5v-converter/blob/main/LICENSE
10. *ac-dc-5v-converter/ac-dc-5v-converter.kicad_sch at main · Logic-Punch/ac-dc-5v-converter · GitHub*. https://github.com/logic-punch/ac-dc-5v-converter/blob/main/ac-dc-5v-converter.kicad_sch
11. *GitHub - jvedder/Biploar-power-supply-KiCAD: A KiCAD PCB project for a simple linear bipolar power supply (+/-15V) from a 24V single-phase transformer. · GitHub*. https://github.com/jvedder/Biploar-power-supply-KiCAD
12. *Biploar-power-supply-KiCAD/LICENSE at main · jvedder/Biploar-power-supply-KiCAD · GitHub*. https://github.com/jvedder/Biploar-power-supply-KiCAD/blob/main/LICENSE
13. *LoadShed/hardware at main · DJM0/LoadShed · GitHub*. https://github.com/DJM0/LoadShed/tree/main/hardware
14. *LoadShed/hardware/LICENSE at main · DJM0/LoadShed · GitHub*. https://github.com/DJM0/LoadShed/blob/main/hardware/LICENSE
15. *GitHub - flisboac/kicad-usb-pd-power-manager: The ultimate USB-PD battery charger module of my dreams. Soon to be shaved into smaller projects, maybe. · GitHub*. https://github.com/flisboac/kicad-usb-pd-power-manager
16. *kicad-usb-pd-power-manager/LICENSE at main · flisboac/kicad-usb-pd-power-manager · GitHub*. https://github.com/flisboac/kicad-usb-pd-power-manager/blob/main/LICENSE
17. *protocentral_fdc2214_hardware/hardware at main · Protocentral/protocentral_fdc2214_hardware · GitHub*. https://github.com/Protocentral/protocentral_fdc2214_hardware/tree/main/hardware
18. *protocentral_fdc2214_hardware/LICENSE at main · Protocentral/protocentral_fdc2214_hardware · GitHub*. https://github.com/Protocentral/protocentral_fdc2214_hardware/blob/main/LICENSE
19. *protocentral_fdc2214_hardware/hardware/brk_fdc2214_v2.kicad_sch at main · Protocentral/protocentral_fdc2214_hardware · GitHub*. https://github.com/Protocentral/protocentral_fdc2214_hardware/blob/main/hardware/brk_fdc2214_v2.kicad_sch
20. *protocentral_tmf8829_hardware/hardware at main · Protocentral/protocentral_tmf8829_hardware · GitHub*. https://github.com/Protocentral/protocentral_tmf8829_hardware/tree/main/hardware
21. *protocentral_tmf8829_hardware/LICENSE at main · Protocentral/protocentral_tmf8829_hardware · GitHub*. https://github.com/Protocentral/protocentral_tmf8829_hardware/blob/main/LICENSE
22. *protocentral_tmf8829_hardware/hardware/brk_tmf8829.kicad_sch at main · Protocentral/protocentral_tmf8829_hardware · GitHub*. https://github.com/Protocentral/protocentral_tmf8829_hardware/blob/main/hardware/brk_tmf8829.kicad_sch
23. *protocentral_pulse_hardware/hardware at main · Protocentral/protocentral_pulse_hardware · GitHub*. https://github.com/Protocentral/protocentral_pulse_hardware/tree/main/hardware
24. *protocentral_pulse_hardware/LICENSE at main · Protocentral/protocentral_pulse_hardware · GitHub*. https://github.com/Protocentral/protocentral_pulse_hardware/blob/main/LICENSE
25. *protocentral_pulse_hardware/hardware/pc_pulse_v4.kicad_sch at main · Protocentral/protocentral_pulse_hardware · GitHub*. https://github.com/Protocentral/protocentral_pulse_hardware/blob/main/hardware/pc_pulse_v4.kicad_sch
26. *protocentral_easyemg_hardware/hardware at main · Protocentral/protocentral_easyemg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyemg_hardware/tree/main/hardware
27. *protocentral_easyemg_hardware/LICENSE at main · Protocentral/protocentral_easyemg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyemg_hardware/blob/main/LICENSE
28. *protocentral_easyemg_hardware/hardware/easyEMG_v2.kicad_sch at main · Protocentral/protocentral_easyemg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyemg_hardware/blob/main/hardware/easyEMG_v2.kicad_sch
29. *protocentral_easyecg_hardware/hardware at main · Protocentral/protocentral_easyecg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyecg_hardware/tree/main/hardware
30. *protocentral_easyecg_hardware/LICENSE at main · Protocentral/protocentral_easyecg_hardware · GitHub*. https://github.com/Protocentral/protocentral_easyecg_hardware/blob/main/LICENSE
31. *protocentral_ads1293/hardware/v2 at main · Protocentral/protocentral_ads1293 · GitHub*. https://github.com/Protocentral/protocentral_ads1293/tree/main/hardware/v2
32. *protocentral_ads1293/LICENSE.md at main · Protocentral/protocentral_ads1293 · GitHub*. https://github.com/Protocentral/protocentral_ads1293/blob/main/LICENSE.md
33. *protocentral_ads1293/hardware/v2/pc_ads1293_brk_v2.kicad_sch at main · Protocentral/protocentral_ads1293 · GitHub*. https://github.com/Protocentral/protocentral_ads1293/blob/main/hardware/v2/pc_ads1293_brk_v2.kicad_sch
34. *s1-ecg-demo/kicad-proj at main · siliconwitchery/s1-ecg-demo · GitHub*. https://github.com/siliconwitchery/s1-ecg-demo/tree/main/kicad-proj
35. *s1-ecg-demo/LICENSE.md at main · siliconwitchery/s1-ecg-demo · GitHub*. https://github.com/siliconwitchery/s1-ecg-demo/blob/main/LICENSE.md
36. *ACCURATE2_EvalBoard/hardware_source at master · boukabache/ACCURATE2_EvalBoard · GitHub*. https://github.com/boukabache/ACCURATE2_EvalBoard/tree/master/hardware_source
37. *ACCURATE2_EvalBoard/LICENSE_HARDWARE.md at master · boukabache/ACCURATE2_EvalBoard · GitHub*. https://github.com/boukabache/ACCURATE2_EvalBoard/blob/master/LICENSE_HARDWARE.md
38. *ACCURATE2_EvalBoard/hardware_source/accurate2_eval.kicad_sch at master · boukabache/ACCURATE2_EvalBoard · GitHub*. https://github.com/boukabache/ACCURATE2_EvalBoard/blob/master/hardware_source/accurate2_eval.kicad_sch
39. *GitHub - NohPei/GeoMCU: Integrated Geophone Boards with programmable gain and an onboard MCU. Can be used over WiFi or wired with an external ADC. · GitHub*. https://github.com/NohPei/GeoMCU
40. *GeoMCU/LICENSE at main · NohPei/GeoMCU · GitHub*. https://github.com/NohPei/GeoMCU/blob/main/LICENSE
41. *iris-128/iris-128b/pcb/iris-128b at main · openic-org/iris-128 · GitHub*. https://github.com/openic-org/iris-128/tree/main/iris-128b/pcb/iris-128b
42. *iris-128/LICENSE at main · openic-org/iris-128 · GitHub*. https://github.com/openic-org/iris-128/blob/main/LICENSE
43. *GitHub - jmears63/batgizmo-logger-kicad: Kicad files for the BatGizmo bat detector hardware. · GitHub*. https://github.com/jmears63/batgizmo-logger-kicad
44. *batgizmo-logger-kicad/LICENSE.md at main · jmears63/batgizmo-logger-kicad · GitHub*. https://github.com/jmears63/batgizmo-logger-kicad/blob/main/LICENSE.md
45. *Phenix-1255-HW/FRDM-SX1255 at main · labdvm/Phenix-1255-HW · GitHub*. https://github.com/labdvm/Phenix-1255-HW/tree/main/FRDM-SX1255
46. *Phenix-1255-HW/LICENSE at main · labdvm/Phenix-1255-HW · GitHub*. https://github.com/labdvm/Phenix-1255-HW/blob/main/LICENSE
47. *BenchRF/hardware at main · gallicchio/BenchRF · GitHub*. https://github.com/gallicchio/BenchRF/tree/main/hardware
48. *BenchRF/LICENSE-HARDWARE.txt at main · gallicchio/BenchRF · GitHub*. https://github.com/gallicchio/BenchRF/blob/main/LICENSE-HARDWARE.txt
49. *BenchRF/hardware/BenchRF.kicad_sch at main · gallicchio/BenchRF · GitHub*. https://github.com/gallicchio/BenchRF/blob/main/hardware/BenchRF.kicad_sch
50. *generic-pan-tilt-pcb/generic-pan-tilt-motor-pcb at main · mitmedialab/generic-pan-tilt-pcb · GitHub*. https://github.com/mitmedialab/generic-pan-tilt-pcb/tree/main/generic-pan-tilt-motor-pcb
51. *generic-pan-tilt-pcb/LICENSE at main · mitmedialab/generic-pan-tilt-pcb · GitHub*. https://github.com/mitmedialab/generic-pan-tilt-pcb/blob/main/LICENSE
52. *generic-pan-tilt-pcb/generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb.kicad_sch at main · mitmedialab/generic-pan-tilt-pcb · GitHub*. https://github.com/mitmedialab/generic-pan-tilt-pcb/blob/main/generic-pan-tilt-motor-pcb/generic-pan-tilt-motor-pcb.kicad_sch
53. *owl-hardware/pcb/controller/src at main · sedlak477/owl-hardware · GitHub*. https://github.com/sedlak477/owl-hardware/tree/main/pcb/controller/src
54. *owl-hardware/LICENSE at main · sedlak477/owl-hardware · GitHub*. https://github.com/sedlak477/owl-hardware/blob/main/LICENSE
55. *owl-hardware/pcb/controller/src/OWL - Rotor v2.kicad_sch at main · sedlak477/owl-hardware · GitHub*. https://github.com/sedlak477/owl-hardware/blob/main/pcb/controller/src/OWL%20-%20Rotor%20v2.kicad_sch
56. *seven-hardware/kicad at main · id8-engineering/seven-hardware · GitHub*. https://github.com/id8-engineering/seven-hardware/tree/main/kicad
57. *seven-hardware/LICENSE at main · id8-engineering/seven-hardware · GitHub*. https://github.com/id8-engineering/seven-hardware/blob/main/LICENSE
58. *seven-hardware/kicad/seven.kicad_sch at main · id8-engineering/seven-hardware · GitHub*. https://github.com/id8-engineering/seven-hardware/blob/main/kicad/seven.kicad_sch
59. *DEV-G2-NANO/kicad at main · theta-machines/DEV-G2-NANO · GitHub*. https://github.com/theta-machines/DEV-G2-NANO/tree/main/kicad
60. *DEV-G2-NANO/LICENSE.txt at main · theta-machines/DEV-G2-NANO · GitHub*. https://github.com/theta-machines/DEV-G2-NANO/blob/main/LICENSE.txt
61. *DEV-G2-NANO/kicad/DEV-G2-NANO.kicad_sch at main · theta-machines/DEV-G2-NANO · GitHub*. https://github.com/theta-machines/DEV-G2-NANO/blob/main/kicad/DEV-G2-NANO.kicad_sch
62. *GitHub - golioth/elixir-hw: An open source hardware device that has cellular, wifi, bluetooth, GPS, and more! · GitHub*. https://github.com/golioth/elixir-hw
63. *elixir-hw/LICENSE at main · golioth/elixir-hw · GitHub*. https://github.com/golioth/elixir-hw/blob/main/LICENSE
64. *Icey/PCB at main · darshg321/Icey · GitHub*. https://github.com/darshg321/Icey/tree/main/PCB
65. *Icey/LICENSE at main · darshg321/Icey · GitHub*. https://github.com/darshg321/Icey/blob/main/LICENSE
66. *Icey/PCB/Icey.kicad_sch at main · darshg321/Icey · GitHub*. https://github.com/darshg321/Icey/blob/main/PCB/Icey.kicad_sch
67. *ESP-32_Based_Avionics_and_Telemetry_Board/Hardware/KiCad_Files at main · devjamescollier/ESP-32_Based_Avionics_and_Telemetry_Board · GitHub*. https://github.com/devjamescollier/ESP-32_Based_Avionics_and_Telemetry_Board/tree/main/Hardware/KiCad_Files
68. *ESP-32_Based_Avionics_and_Telemetry_Board/LICENSE at main · devjamescollier/ESP-32_Based_Avionics_and_Telemetry_Board · GitHub*. https://github.com/devjamescollier/ESP-32_Based_Avionics_and_Telemetry_Board/blob/main/LICENSE
69. *usb-can-rs485-dongle/hardware/rev-a at main · Mehdi-Ldj/usb-can-rs485-dongle · GitHub*. https://github.com/Mehdi-Ldj/usb-can-rs485-dongle/tree/main/hardware/rev-a
70. *usb-can-rs485-dongle/LICENSE at main · Mehdi-Ldj/usb-can-rs485-dongle · GitHub*. https://github.com/Mehdi-Ldj/usb-can-rs485-dongle/blob/main/LICENSE
71. *usb-can-rs485-dongle/hardware/rev-a/CAN485-dongle.kicad_sch at main · Mehdi-Ldj/usb-can-rs485-dongle · GitHub*. https://github.com/Mehdi-Ldj/usb-can-rs485-dongle/blob/main/hardware/rev-a/CAN485-dongle.kicad_sch
72. *cb-eval-board/cb-eval-board at main · PionixPublic/cb-eval-board · GitHub*. https://github.com/PionixPublic/cb-eval-board/tree/main/cb-eval-board
73. *cb-eval-board/LICENSE at main · PionixPublic/cb-eval-board · GitHub*. https://github.com/PionixPublic/cb-eval-board/blob/main/LICENSE
74. *CANBOB/hardware/PCB at main · Mage-Control-Systems-Ltd/CANBOB · GitHub*. https://github.com/Mage-Control-Systems-Ltd/CANBOB/tree/main/hardware/PCB
75. *CANBOB/LICENSE-CERN-OHL-P at main · Mage-Control-Systems-Ltd/CANBOB · GitHub*. https://github.com/Mage-Control-Systems-Ltd/CANBOB/blob/main/LICENSE-CERN-OHL-P
76. *GitHub - Nicolai-Electronics/tanmatsu-addon-catt-can · GitHub*. https://github.com/Nicolai-Electronics/tanmatsu-addon-catt-can
77. *tanmatsu-addon-catt-can/LICENSE at main · Nicolai-Electronics/tanmatsu-addon-catt-can · GitHub*. https://github.com/Nicolai-Electronics/tanmatsu-addon-catt-can/blob/main/LICENSE
78. *tanmatsu-addon-catt-can/catt_can.kicad_sch at main · Nicolai-Electronics/tanmatsu-addon-catt-can · GitHub*. https://github.com/Nicolai-Electronics/tanmatsu-addon-catt-can/blob/main/catt_can.kicad_sch
79. *AK4619_Module/AK4619_Module at main · YamamotoWorksDev/AK4619_Module · GitHub*. https://github.com/YamamotoWorksDev/AK4619_Module/tree/main/AK4619_Module
80. *AK4619_Module/LICENSE at main · YamamotoWorksDev/AK4619_Module · GitHub*. https://github.com/YamamotoWorksDev/AK4619_Module/blob/main/LICENSE
81. *AK4619_Module/AK4619_Module/AK4619_Module.kicad_sch at main · YamamotoWorksDev/AK4619_Module · GitHub*. https://github.com/YamamotoWorksDev/AK4619_Module/blob/main/AK4619_Module/AK4619_Module.kicad_sch
82. *TAD5142_Module/TAD5142_Module at main · YamamotoWorksDev/TAD5142_Module · GitHub*. https://github.com/YamamotoWorksDev/TAD5142_Module/tree/main/TAD5142_Module
83. *TAD5142_Module/LICENSE at main · YamamotoWorksDev/TAD5142_Module · GitHub*. https://github.com/YamamotoWorksDev/TAD5142_Module/blob/main/LICENSE
84. *TAD5142_Module/TAD5142_Module/TAD5142_Module.kicad_sch at main · YamamotoWorksDev/TAD5142_Module · GitHub*. https://github.com/YamamotoWorksDev/TAD5142_Module/blob/main/TAD5142_Module/TAD5142_Module.kicad_sch
85. *GitHub - pedalboard/pedalboard-hw: pedalboard audio midi processor open hardware · GitHub*. https://github.com/pedalboard/pedalboard-hw
86. *pedalboard-hw/LICENSE.txt at main · pedalboard/pedalboard-hw · GitHub*. https://github.com/pedalboard/pedalboard-hw/blob/main/LICENSE.txt
87. *pedalboard-hw/pedalboard-hw.kicad_sch at main · pedalboard/pedalboard-hw · GitHub*. https://github.com/pedalboard/pedalboard-hw/blob/main/pedalboard-hw.kicad_sch
88. *Sonatino/kicad_project at main · luminationlabs/Sonatino · GitHub*. https://github.com/luminationlabs/Sonatino/tree/main/kicad_project
89. *Sonatino/LICENSE.txt at main · luminationlabs/Sonatino · GitHub*. https://github.com/luminationlabs/Sonatino/blob/main/LICENSE.txt
90. *Sonatino/kicad_project/Sonatino.kicad_sch at main · luminationlabs/Sonatino · GitHub*. https://github.com/luminationlabs/Sonatino/blob/main/kicad_project/Sonatino.kicad_sch
91. *suma/hardware/suma-v-0-rev-b at main · piruetasxyz/suma · GitHub*. https://github.com/piruetasxyz/suma/tree/main/hardware/suma-v-0-rev-b
92. *suma/LICENSE.md at main · piruetasxyz/suma · GitHub*. https://github.com/piruetasxyz/suma/blob/main/LICENSE.md
93. *suma/hardware/suma-v-0-rev-b/suma-v-0-rev-b.kicad_sch at main · piruetasxyz/suma · GitHub*. https://github.com/piruetasxyz/suma/blob/main/hardware/suma-v-0-rev-b/suma-v-0-rev-b.kicad_sch
94. *GitHub - pmatecki97/linear-lab-psu-0-30v-3a: 0-30V / 0-3A Linear Laboratory Power Supply (CV/CC) — KiCad 10 PCB (Rev 1.1), LTspice simulations, analytical BOM & bench verification. · GitHub*. https://github.com/pmatecki97/linear-lab-psu-0-30v-3a
95. *iris-128/NOTICE at main · openic-org/iris-128 · GitHub*. https://github.com/openic-org/iris-128/blob/main/NOTICE
96. *bms-cmu-bq79616-hardware/NOTICE.md at main · gerhardmalberg/bms-cmu-bq79616-hardware · GitHub*. https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/main/NOTICE.md
97. *GitHub - boukabache/ACCURATE2_EvalBoard: This system is designed to facilitate ultra-low current measurements down to Femtoammeter using CERN ACCURATE 2A ASIC. · GitHub*. https://github.com/boukabache/ACCURATE2_EvalBoard
