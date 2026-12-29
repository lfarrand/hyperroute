# Round 2 circuit and board sources

**29 December 2026.** Start with the 16-cell monitor, BenchRF and the RoboJackets motor board.
They cover repeated analog inputs, RF routing and motor drive. Use the SISim reflection case
and DPSpice buck as small numerical checks. Reserve public benchmarks for development checks.

We found **60 new KiCad board families from 24 repository owners**, with 296 linked schematics.
The [manifest](new_sources_manifest.json) also lists eight SPICE collections, three synthetic PCB
fixtures and 16 holds or exclusions. All 87 rows have `training_approved: false`.
No source has permission to enter a local index, a training run or a release on this study alone.

## What we checked

We started from [Round 1](../ai-training-circuits-2026-12-29/NOTES.md) and its 83 records at
`9f5214c32466672582064fc78fe53c24151950f3`. We compared repository identities, paths and
known lineage, including renamed projects and KiCad demo copies. For example, the
[NXP ESC](https://github.com/NXP-Robotics/MR-ESC-AM32/blob/f58936e02cddcc2485b7081c1b3d49c61cb4df64/README.md) identifies itself as the earlier MCXA board. We excluded the alias. We kept one module of each revision series, one
board of the pan-tilt assembly, one of easyECG and easyEMG, and the original PSU breakout
instead of also counting the [derived GPU backplane](https://github.com/antmicro/gpu-cluster-backplane/blob/d06fb36ab9366b23f5dfe65a2ce383bb3d836ea8/README.md).

For each candidate we resolved the commit and recursive Git tree, read the licence and README,
checked nested terms and scanned the selected files for notices, component suppliers and conflicts.
We matched downloaded bytes to the Git blob IDs. [File checks](file_checks.json) lists the
commit, tree and SHA-256 of each proposed input and its supporting evidence, keyed by manifest ID.
The 402 input hashes cover 60 boards, 296 sheets, 40 SPICE files including the cell filter,
and three synthetic board and case pairs. Evidence hashes give no permission to use those files as inputs.

Each board has a matching root schematic, placed footprints and copper segments. We followed
quoted sheet references from the root, counted reused files once and left out six unlinked sheets.
The PCB format dates range from `20211014` to `20260206`. All 60 sorted lists of straight
track endpoint pairs differ, even ignoring segment order and direction. There are 11,729 footprint
instances and 140,529 such segments. These counts include mechanical footprints and locked tracks.
They measure file content. They cannot establish connectivity, design quality or human authorship.

Treat these as **60 candidate families, zero sealed families**. The design-level screen cannot
detect every translated layout, reused subcircuit or undocumented fork. Antmicro accounts for 33.
Cap its share per batch and run an owner-held-out comparison. Keep all revisions, equivalent
graphs and generated descendants together across both rounds. Reserve the existing holdouts.
We did not open their boards, run third-party software, simulate decks, run DRC or train a model.

## Ranked starter boards

Ranks favor a distinct engineering problem, a clear hardware grant and useful design context.
Links open the checked PCB. The last column proposes a check for each board.
Counts are footprints / straight segments. Use the first 25 for initial review, then add
the remaining families to fill gaps or test transfer.

| Rank | Board | Domain | Counts | First check |
|---:|---|---|---:|---|
| 1 | [bms-cmu-bq79616-hardware](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/9aa976c289820253000bae025cf8e88dceaa9ef1/design/battery_management_system_cell_monitoring_unit.kicad_pcb) | 16S battery management | 198 / 1316 | Trace a cell tap through the filter to the monitor. Compare the Qucs-S export separately. |
| 2 | [BenchRF](https://github.com/gallicchio/BenchRF/blob/16c3e2fb4a028b9525484d5ff66e5f32a3fec9ad/hardware/BenchRF.kicad_pcb) | RF switch matrix | 507 / 4977 | Follow instrument ports through the switches to the calibration routes. Group boards that reuse the controller placement. |
| 3 | [robocup-pcb](https://github.com/RoboJackets/robocup-pcb/blob/dfdf81a12ed3a483fe5ddf723f1c6dfbae9436b3/boards/rev-2026/motorboard-v1.0/motorboard-v1.0.kicad_pcb) | Robot motor drive | 315 / 2038 | Compare phase connectivity and the supply return around the driver. |
| 4 | [oculink-10gbe-adapter](https://github.com/antmicro/oculink-10gbe-adapter/blob/abfbcdadc1af2e11104028f391b94d634748a3f2/oculink-to-10gbe-adapter.kicad_pcb) | Dual 10GBASE-T PHY | 512 / 2257 | Compare two PHY escapes on one board. Keep both ports together. |
| 5 | [Dual-Channel_Embedded_Power_Supply_Board](https://github.com/devjamescollier/Dual-Channel_Embedded_Power_Supply_Board/blob/28c0d373279e8f39a8755ebc16b77757f787f8c9/Hardware/KiCad_Files/Dual-Channel_Embedded_Power_Control.kicad_pcb) | Dual buck supply | 64 / 117 | Separate the 5 V and 3.3 V loops and locate their shared input. |
| 6 | [polarfire-som](https://github.com/antmicro/polarfire-som/blob/1c787f6b8bb91cfc65c87a11866b2d13cb3f11a0/polarfire-som.kicad_pcb) | RISC-V FPGA module | 473 / 11271 | Check dense escape against power sequencing and module pin constraints. |
| 7 | [GeoMCU](https://github.com/NohPei/GeoMCU/blob/fb6f89dc168761988e760ff747835060ed9c4fc7/GeoMCU.kicad_pcb) | Geophone instrumentation | 80 / 483 | Separate the transducer interface from controller activity. |
| 8 | [usb-can-rs485-dongle](https://github.com/Mehdi-Ldj/usb-can-rs485-dongle/blob/18fc8509f1d39d90e03c8ba5171ad3fe2d79c279/hardware/rev-a/CAN485-dongle.kicad_pcb) | USB, CAN and RS-485 | 77 / 557 | Trace the two field buses independently back to USB. |
| 9 | [signal-integrity-test-board](https://github.com/antmicro/signal-integrity-test-board/blob/de0b5922c372481bb146cbd1d0a9f3b7e97c124a/si-simulation-test-board.kicad_pcb) | Signal integrity test coupon | 28 / 113 | Extract the different trace topologies as a single controlled comparison. |
| 10 | [s1-ecg-demo](https://github.com/siliconwitchery/s1-ecg-demo/blob/f85b773d3926a88981b9f5d7f4774da87205f4d1/kicad-proj/s1-ecg-demo.kicad_pcb) | ECG analog front end | 57 / 254 | Locate the AD8233 input and its return beside a radio module. |
| 11 | [kria-k26-devboard](https://github.com/antmicro/kria-k26-devboard/blob/9ead4dfc5b29fa9308206ccdfe013dd8f6d93b67/kria-k26-devboard.kicad_pcb) | FPGA carrier | 660 / 20447 | Use connector fan-out and local power density as congestion features. |
| 12 | [cb-eval-board](https://github.com/PionixPublic/cb-eval-board/blob/4b71526c811eeb8301a01fa5e46e48c1943d0da9/cb-eval-board/cb-eval-board.kicad_pcb) | EV charging interface | 264 / 2319 | Trace the boundary between the module and its external interfaces. |
| 13 | [ov9281-camera-board](https://github.com/antmicro/ov9281-camera-board/blob/ea69666fa06f66a0691e50eebff9356cc2a08e32/ov9281-dual-camera-board.kicad_pcb) | Dual imaging sensors | 82 / 1108 | Compare parallel camera channels without splitting repeated geometry. |
| 14 | [pedalboard-hw](https://github.com/pedalboard/pedalboard-hw/blob/a5da295ab9cdf77b1722d2244231fc5e60a1fc20/pedalboard-hw.kicad_pcb) | Audio and MIDI | 169 / 2121 | Locate the audio path relative to control and power nets. |
| 15 | [generic-pan-tilt-pcb](https://github.com/mitmedialab/generic-pan-tilt-pcb/blob/9a0c21770e967b68a4ab5e6a5ae65d44953b1125/generic-pan-tilt-pcb/generic-pan-tilt-pcb.kicad_pcb) | Robotic pan and tilt | 91 / 1001 | Map motor and home-sensor connectors on the controller. |
| 16 | [sdi-mipi-video-converter-hw](https://github.com/antmicro/sdi-mipi-video-converter-hw/blob/5e181748d4a3a20ef88889025bc3085ef7652e36/sdi-mipi-video-converter.kicad_pcb) | SDI and MIPI video | 396 / 6906 | Trace video through the CrossLink-NX bridge and identify clock crossings. |
| 17 | [CANBOB](https://github.com/Mage-Control-Systems-Ltd/CANBOB/blob/62c61373314aa8868e0dece16168d2609cbe5602/hardware/PCB/CANBOB%20%28MAGE-CANBOB-003%29.kicad_pcb) | USB or SPI to CAN | 98 / 785 | Check interface alternatives and connector assignments across sheets. |
| 18 | [job-pcie-switch-expansion](https://github.com/antmicro/job-pcie-switch-expansion/blob/753b86c4d2aa397214f0034f7df3e523d91dfd05/jetson-orin-baseboard-pcie-switch-expansion.kicad_pcb) | PCIe switch expansion | 356 / 4073 | Identify lane groups and rank escape bottlenecks around the switch. |
| 19 | [protocentral_fdc2214_hardware](https://github.com/Protocentral/protocentral_fdc2214_hardware/blob/fa7d920b12e2d583bde3b135f1471377d15f1b4b/hardware/brk_fdc2214_v2.kicad_pcb) | Capacitance conversion | 38 / 215 | Identify the FDC2214 measurement nets and potential coupling neighbors. |
| 20 | [ADAU1701_module](https://github.com/Kononenko-K/ADAU1701_module/blob/b05cf09906c4bbb11d92d8b18b25df11f1327d8f/Hardware/dspmodule.kicad_pcb) | Audio DSP | 92 / 840 | Follow the ADAU1701 signal path and isolated programming interface. |
| 21 | [audio-latency-tester-board](https://github.com/antmicro/audio-latency-tester-board/blob/cf6d05479603d389196fdf30fa8023efb569793a/audio-latency-tester-board.kicad_pcb) | Audio latency instrumentation | 240 / 2038 | Locate stimulus and observation points for a latency measurement. |
| 22 | [DEV-G2-NANO](https://github.com/theta-machines/DEV-G2-NANO/blob/aaea83479fd6d5a84c3b7ba7949092fed5298f8d/kicad/DEV-G2-NANO.kicad_pcb) | Robotics MCU | 141 / 993 | Compare MCU escape, local supply and peripheral placement. |
| 23 | [gmsl-deserializer](https://github.com/antmicro/gmsl-deserializer/blob/43d9aad97bb4ee6b41d31b778ddc4b8d0eceaa63/gmsl-deserializer.kicad_pcb) | Automotive camera receiver | 237 / 2057 | Locate serial camera ingress and the transition to the output bus. |
| 24 | [Smartphone-GNSS-Booster](https://github.com/taroz/Smartphone-GNSS-Booster/blob/ec9da30ba198a847f7cb373c9e489bc4fc7350b3/gnss-booster/gnss-booster.kicad_pcb) | GNSS RF front end | 19 / 23 | Trace the receive path only. Check local restrictions before any RF test. |
| 25 | [Biploar-power-supply-KiCAD](https://github.com/jvedder/Biploar-power-supply-KiCAD/blob/dbc2c6033f98b8297a6a8a4374471db937e0404e/Bipolar%20power%20supply.kicad_pcb) | Bipolar linear supply | 37 / 125 | Check polarity and separation of the two rails around their common reference. |
| 26 | [lpddr4-test-board](https://github.com/antmicro/lpddr4-test-board/blob/5c8b5d3c27d6f3e802dc2d9022a1b1e87b725e5b/lpddr4-test-board.kicad_pcb) | FPGA memory controller | 497 / 5404 | Use memory bank topology and bus escape. Group related DDR test platforms. |
| 27 | [Sonatino](https://github.com/luminationlabs/Sonatino/blob/3dd28dbe4b71d82ec803c49cec8aa8b425756f4b/kicad_project/Sonatino.kicad_pcb) | Wireless audio | 129 / 2161 | Study radio-module placement next to audio circuitry. |
| 28 | [vna-se-probe](https://github.com/antmicro/vna-se-probe/blob/96d6af354c2ff3c1c5f82fabbc4676161fc8804b/vna-se-probe.kicad_pcb) | Single-ended VNA probe | 5 / 3 | Study the launch and return geometry. Too few traces for a routing benchmark. |
| 29 | [protocentral_tmf8829_hardware](https://github.com/Protocentral/protocentral_tmf8829_hardware/blob/17deb719c1bf0ca0ca60c55ef749d6107e5f40d8/hardware/brk_tmf8829.kicad_pcb) | Time-of-flight sensor | 24 / 133 | Recover sensor and host wiring from a compact board. |
| 30 | [thunderbolt-gpu-adapter](https://github.com/antmicro/thunderbolt-gpu-adapter/blob/38c0fec2c90b4de71055595fcaaffbbabae7975a/thunderbolt-gpu-adapter.kicad_pcb) | Thunderbolt to PCIe | 371 / 3328 | Map a four-lane link through its bridge. |
| 31 | [AK4619_Module](https://github.com/YamamotoWorksDev/AK4619_Module/blob/516a69de74d0e167ecbf3c3fb6360e562255ea64/AK4619_Module/AK4619_Module.kicad_pcb) | Multichannel codec | 58 / 248 | Compare analog channel symmetry and digital clock routes. |
| 32 | [artix-dc-scm](https://github.com/antmicro/artix-dc-scm/blob/b9856f78179fce0739a4955dd4ed5f912619efe6/artix-dc-scm.kicad_pcb) | Server management FPGA | 546 / 12682 | Inspect dense control buses across the management connector. |
| 33 | [kicad-usb-pd-power-manager](https://github.com/flisboac/kicad-usb-pd-power-manager/blob/d9a3df8f7c786e2cf9ca4c8c12eb74aa3b1ab28f/toy-usb-pd-power-manager.kicad_pcb) | USB PD battery charger | 179 / 1453 | Separate negotiation, charging and power paths. The author marks this unfinished. |
| 34 | [sdi-fiber-adapter](https://github.com/antmicro/sdi-fiber-adapter/blob/e496cd34dfe9626a09184513fb3891cd92e85ed7/sdi-fiber-adapter.kicad_pcb) | Optical video link | 212 / 1378 | Map electrical input and optical module boundaries. |
| 35 | [ethernet-pmod](https://github.com/swetland/ethernet-pmod/blob/a9add2332c45e6b08aac4c5f9187f12ab66ab294/kicad/ethernet-pmod.kicad_pcb) | Ethernet peripheral | 26 / 264 | Trace the peripheral through the host header. |
| 36 | [infrared-irradiance-probe](https://github.com/antmicro/infrared-irradiance-probe/blob/d4891186544986e55678eab5d64815dd76db3088/ir-irradiance-probe.kicad_pcb) | Optical irradiance probe | 59 / 330 | Identify detector, bias and output nets. |
| 37 | [protocentral_pulse_hardware](https://github.com/Protocentral/protocentral_pulse_hardware/blob/727cde509b425dbb86fd5270109e8738731468c7/hardware/pc_pulse_v4.kicad_pcb) | Optical pulse sensor | 16 / 73 | Check the optical sensor supply and I/O boundary. |
| 38 | [stm32h7-hdmi-board](https://github.com/antmicro/stm32h7-hdmi-board/blob/bc07c51c77eebd053504ec112637fbef24138bd6/stm32h7-hdmi-board.kicad_pcb) | MCU video output | 835 / 12211 | Find the display path in a dense controller design. |
| 39 | [uMyo_v3_1_pcb](https://github.com/ultimaterobotics/uMyo_v3_1_pcb/blob/5f48f3c6a8d6fb89891b63452a1bcd67582b2b71/uMyo_v3_1/uMyo_v3_1.kicad_pcb) | Wearable EMG | 53 / 537 | Separate sensing and radio subcircuits. |
| 40 | [com-express-7-baseboard](https://github.com/antmicro/com-express-7-baseboard/blob/4811fd8491dbe0cbbb738e127d3f7d1d6c1f8126/com-express-7-baseboard.kicad_pcb) | COM Express carrier | 815 / 9306 | Study high fan-out connector topology on a large carrier. |
| 41 | [flickerless-led-driver](https://github.com/antmicro/flickerless-led-driver/blob/9c6c76db2cb172410f9d1948c787443243fbc0d7/lz1-led-driver.kicad_pcb) | Infrared LED driver | 44 / 161 | Trace the emitter current path. |
| 42 | [protocentral_easyecg_hardware](https://github.com/Protocentral/protocentral_easyecg_hardware/blob/a705a81940e6a33ae04adca9de630213702886a7/hardware/easyECG.kicad_pcb) | ECG acquisition | 64 / 269 | Map the I/O sheet. Keep easyEMG in the same family. |
| 43 | [machx05-espi-debugger](https://github.com/antmicro/machx05-espi-debugger/blob/9f2169e18d5ff8ab27b8be687c15bf348625a739/machxo5-espi-debugger.kicad_pcb) | FPGA bus debugger | 243 / 2079 | Distinguish monitored bus signals from debug outputs. |
| 44 | [canbardo](https://github.com/CANbardo/canbardo/blob/f8039cdb47e5a8b519c09cd2419a08294491fed3/Kicad_8_files/CANbardo.kicad_pcb) | USB CAN adapter | 103 / 534 | Compare transceiver placement with CANBOB. |
| 45 | [programmable-led-panel](https://github.com/antmicro/programmable-led-panel/blob/1222b9447923657204ecf1d73e3b02683ad8c133/led-panel.kicad_pcb) | Programmable LED matrix | 315 / 3031 | Use repeated channels to test grouping. |
| 46 | [TAD5142_Module](https://github.com/YamamotoWorksDev/TAD5142_Module/blob/8e23ce1d0ae132a5e399aad54c3ffb56bc85c461/TAD5142_Module/TAD5142_Module.kicad_pcb) | Audio converter | 20 / 115 | Inspect the compact analog and serial audio boundary. |
| 47 | [cvbs-mipi-bridge](https://github.com/antmicro/cvbs-mipi-bridge/blob/7cbcec2bceaf6e1efd25cce1d73ff4989dfcfe02/cvbs-mipi-bridge.kicad_pcb) | Composite video capture | 116 / 571 | Follow analog video into the digital camera interface. |
| 48 | [TinyHub](https://github.com/metro94/TinyHub/blob/71cc221146b7838203234cabfecb61e0fe65e7a8/TinyHub.kicad_pcb) | USB hub | 28 / 191 | Group all four downstream ports. |
| 49 | [scalenode-cm4-baseboard](https://github.com/antmicro/scalenode-cm4-baseboard/blob/77f5bf281d13e43154cac9645f7cc22a82e56971/scalenode-cm4-baseboard.kicad_pcb) | Compute module baseboard | 146 / 2411 | Check mechanical constraints at module connectors. |
| 50 | [hdmi-edid-debug-board](https://github.com/antmicro/hdmi-edid-debug-board/blob/615be304c1d2a9ef7a1195692e9f67fb8a41cab3/hdmi-edid-debug-board.kicad_pcb) | Display diagnostics | 110 / 1238 | Trace EDID control lines beside the display path. |
| 51 | [m2-smart-iot-module](https://github.com/antmicro/m2-smart-iot-module/blob/c986781e695ddd2d98287446182a0243d5538d26/m2-smart-iot-module.kicad_pcb) | M.2 IoT module | 212 / 1599 | Map host signals to the module edge. |
| 52 | [pmod-i3c-sensor-board](https://github.com/antmicro/pmod-i3c-sensor-board/blob/5ee5d34ff918422fe7af59f7ffdc9d4bdabf18a7/pmod-i3c-sensor-board.kicad_pcb) | I3C sensor array | 96 / 634 | Compare three sensor taps on the same bus. |
| 53 | [d1600e-psu-breakout](https://github.com/antmicro/d1600e-psu-breakout/blob/3802831dcd6c9c6e278216771e92ca7fe3f9ae41/d1600e-psu-breakout-board.kicad_pcb) | Server power distribution | 237 / 981 | Trace supply fan-out. Group the derived GPU backplane here. |
| 54 | [cm4-baseboard-lvds-adapter](https://github.com/antmicro/cm4-baseboard-lvds-adapter/blob/4af945ed558e58e4b8aea6fe909fc33d78b63f6f/cm4-lvds-adapter.kicad_pcb) | DSI to LVDS bridge | 155 / 1420 | Identify differential-pair groups on each side. |
| 55 | [ict-baseboard](https://github.com/antmicro/ict-baseboard/blob/181d6ed7d2d9dfb358dd2b64046e3debdf4ee9ac/ict-baseboard.kicad_pcb) | In-circuit test controller | 277 / 1672 | Trace fixture I/O and identify repeated ports. |
| 56 | [arty-mpw-tester](https://github.com/antmicro/arty-mpw-tester/blob/c64492d83d047bd3952230fe0b702917c94397f1/arty-mpw-tester.kicad_pcb) | Silicon test interface | 122 / 1456 | Map test signals across the expansion headers. |
| 57 | [hdmi-mipi-bridge](https://github.com/antmicro/hdmi-mipi-bridge/blob/6c683289a3191ee6c92cf4f9065ca9b6cb2c0784/antmicro-hdmi-mipi-bridge-hw.kicad_pcb) | HDMI capture | 121 / 1643 | Check the digital video input and camera-bus output. |
| 58 | [ftdi-toolkit](https://github.com/antmicro/ftdi-toolkit/blob/6e39ebff19d7230bfa5b8266008d1ca5334f2021/debug-toolkit.kicad_pcb) | USB debug adapter | 130 / 1410 | Separate host control and target I/O. |
| 59 | [video-latency-testing-probe](https://github.com/antmicro/video-latency-testing-probe/blob/11b064b07e9aaab68bd64044f42839bb530be62c/video-latency-testing-probe.kicad_pcb) | Video latency probe | 94 / 980 | Locate the probe signal relative to support circuitry. |
| 60 | [optiga-tpm](https://github.com/antmicro/optiga-tpm/blob/e708e7fb2e808baee222dfdc8625663d305d759e/optiga-tpm.kicad_pcb) | Hardware trust module | 40 / 189 | Check serial host wiring and local decoupling. |

## SPICE and physical examples

These are the Tier B candidates in priority order. Each link opens an inspected input.
The file list is deliberately narrower than the project licence. Do not execute a downloaded
control block, include file, solver or generator. Extract allowed statements into a trusted harness.

| Rank | Source | Exact use |
|---:|---|---|
| 1 | [SISim](https://github.com/HaiwenZhang/SISim/blob/0eb4d1b70ff5d2caf58b0c30cc18c6008b2e6773/cases/tline/tdr_reflections.sp) | 12 basic decks and two transmission-line tests out of 57. In the ideal 50 ohm case, a 0.2 ns launch and 0.5 ns one-way delay predict opposite return steps at about 1.2 ns for open and short. Check the [coupled line](https://github.com/HaiwenZhang/SISim/blob/0eb4d1b70ff5d2caf58b0c30cc18c6008b2e6773/cases/tline/w_coupled_xtalk.sp) separately for W-element support. Exclude vendor IBIS and Touchstone inputs. |
| 2 | [DPSpice](https://github.com/doyun-gu/dpspice-ecce2026/blob/e83f2a64ab12e822ff6e8a14dc6c9315676a9de6/src/dpspice/data/examples/buck_sync.sp) | Ten examples cover synchronous buck, boost with and without a snubber, inverting buck-boost, diode rectification and a resonant bridge. The 12 V buck at duty 0.4 has an ideal 4.8 V reference. Group parameter variants. Omit LTspice validation copies and review the method patent note. |
| 3 | [Mayur710 filters](https://github.com/Mayur710/PSICE-SIMULATIONS/blob/06168cbb7a50e1de35e1c6e7f9daf32ed23d7582/1st%20order%20passive%20low%20pass%20filter/Low_Pass_Filter.cir) | Eight passive RC, RL and RLC decks out of 31. Reject active examples that load nom.lib and any unresolved transistor models. Pair AC and step cases by topology. |
| 4 | [Pathfinder3D](https://github.com/Pathfinder3D/semiconductor-examples/blob/06fc193af52a40ee1eb4c017a3e8a0e07822c402/rc-filter/filter.cir) | Two Apache-tagged divider and RC controls. Check the 10 kilohm, 200 fF time constant of 2 ns. |
| 5 | [Power conversion](https://github.com/engineer-e/Design-and-Simulation-of-Power-Conversion/blob/42f93ff1a3c23fe51170aa3a6503db09fa375a1c/half_wave_rectifier/code_arrangement_form1/half_wave_rectifier.cir) | One BSD-3-Clause half-wave rectifier. Six arrangements of the same lesson do not supply six independent designs. |
| 6 | [AnalogNetlistLabel](https://github.com/XIAHONGYUU/AnalogNetlistLabel/blob/8cefac8bbd1c39b7b1859c02c4f8280598ed3503/examples/generic_ota/generic_ota.sp) | One synthetic OTA role-label fixture. It explicitly disclaims a working SKY130 design. Exclude the external benchmark. |
| 7 | [UnitScope](https://github.com/jsung1997/UnitScope/blob/4002cfbe4edffb1b224fc7e5d079f825bef5f875/data/examples/sample.sp) | Two differential pair fragments for bias and mirror recognition. No operating-point labels. |
| 8 | [LED and switch](https://github.com/fbetancourt-dev/eda-ngspice-simulation-guide/blob/626a7bb30610a530ee9705858b790400e5f9bb16/examples/spice_led_button/led_button_demo.cir) | One pulse-driven example. Derive load current with the correct supply sign. Discard its control block. |
| 9 to 11 | [Power integrity](https://github.com/gerhardmalberg/pcb-pi-lab/blob/8b57a4f70e175a6f37477bf7a177d2b9454e33b4/NOTICE), [electromagnetics](https://github.com/gerhardmalberg/pcb-em-lab/blob/aa11742b218727fb48810b759712b87a9ba46308/examples/differential-pair/README.md) and [thermal](https://github.com/gerhardmalberg/pcb-thermal-lab/blob/df0f63b753a11d865cbe7128c5cdfece37c38258/examples/layered-via/README.md) | Three Apache-2.0 synthetic fixtures with their own case JSON. Compare a two-load PDN, differential pair and layered via. Exclude solver code, dependencies and imported designs. Count none as a human board. |

The [battery filter export](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/9aa976c289820253000bae025cf8e88dceaa9ef1/sim/spice/cell-voltage-input-filter/circuit/wired-export.cir) supplies a separate topology check against the
[cell monitor](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/9aa976c289820253000bae025cf8e88dceaa9ef1/README.md). It is a Qucs-S netlist fragment. Supply analysis controls independently.
Do not infer a production rating from any of these examples. We did not establish a permissive,
validated bulk set for GaN, flyback, PFC, measured EMC or safety-critical battery and motor behavior.
Use independent expert examples and measurements for those gaps.

## Rights and exclusions

The manifest follows Round 1. `true` means the checked grant supports a commercial candidate
within the named scope. `null` holds unresolved rights. `false` excludes the source under the
permissive pack policy. Rank zero always blocks import. No licence here guarantees the legal
status of weights. Check copying, retrieval, training, source distribution and memorized output
separately. Reject an unknown revision, digest or permission.

- The boards comprise 34 Apache-2.0 projects, 25 CERN-OHL-P-2.0 projects and BenchRF with
  both CERN-OHL-P-2.0 and MIT material. Preserve copyright, licence, disclaimers, changes,
  applicable NOTICE files and CERN product notices. Check patents, marks and attribution.
  Retain BSD non-endorsement terms. Do not extract standalone symbols, footprints, embedded
  graphics, logos, STEP models, vendor data, firmware or libraries. Exclude everything outside
  the file list. Recheck embedded assets before authorizing each extraction.
- [Cell monitor notices](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/9aa976c289820253000bae025cf8e88dceaa9ef1/NOTICE.md) distinguish original assets from KiCad libraries with
  the design exception. Its [register](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/9aa976c289820253000bae025cf8e88dceaa9ef1/docs/generated/library-provenance.csv) marks 38 entries cleared_original.
  That is the publisher's record. [BenchRF](https://github.com/gallicchio/BenchRF/blob/16c3e2fb4a028b9525484d5ff66e5f32a3fec9ad/LICENSE) identifies [Raspberry Pi material](https://github.com/gallicchio/BenchRF/blob/16c3e2fb4a028b9525484d5ff66e5f32a3fec9ad/gen/rpi_minimal/LICENSE.txt)
  in controller placement and footprints. Carry the MIT notice. The author credits Claude.
  Exclude generated reviews, chat logs and patches, and keep it out of human holdouts.
- [CANBOB](https://github.com/Mage-Control-Systems-Ltd/CANBOB/blob/62c61373314aa8868e0dece16168d2609cbe5602/README.md) and [Open Pedalboard](https://github.com/pedalboard/pedalboard-hw/blob/a5da295ab9cdf77b1722d2244231fc5e60a1fc20/README.md) link OSHWA records UK000085 and CH000023.
  We used the hardware licences. CANBOB separates MIT firmware and CC BY documentation.
  Treat the NXP, Nordic, Lattice, ESP32 and other chips on independent boards as components.
  No manufacturer catalogue, reference manual or vendor simulation model enters the queue.
- Report 1's [OSM-L processor sheet](https://github.com/antmicro/osm-l-bmc-som/blob/241e7d299ee2facb4149a8df5f21f0102b09e6a9/ap.kicad_sch) contains a License property of NDA despite the
  Apache root. QuickFeather has a share-alike root. ARVSOM's PCB still identifies KiCad 5.
  [ESP32-P4](https://github.com/OLIMEX/ESP32-P4-DevKit/blob/faba2310b5d2b9627992398f36c2fa7e0fa3f50d/README.md) uses strongly reciprocal hardware terms. We did not extend any vendor's
  software grant to its PCB.
- [CERN ACCURATE](https://github.com/boukabache/ACCURATE2_EvalBoard/blob/7ba23bdc660fb232a2bcb783df9d95c5cc768b11/hardware_source/ACCURATE%20ASIC.kicad_sch) contains CC BY-SA symbol notices including a limited schematic waiver.
  [Iris](https://github.com/openic-org/iris-128/blob/11a960ee4e2f1894588fb71ddbc1d89d58b71881/NOTICE) reserves manufacturer models. The [Daisy library](https://github.com/daisyaudio/Seed3-DevKit-Eurorack/blob/5f979f2d4fa3e2eded1152127a567347f031e893/pcb/Seed3-DevKit-Eurorack/libs/License.txt) has separate
  SnapMagic terms. The [lab supply schematic](https://github.com/pmatecki97/linear-lab-psu-0-30v-3a/blob/3e73d85216523c99861ef4eda9b9acf1732c07b8/hardware/Zasilacz_laboratoryjny.kicad_sch) says MIT while the root says CERN-OHL-P.
  Hold all four. Keep software and component grants separate from the design.
- No separate DATA_LICENSE was found in the candidate trees. A code licence alone cannot
  clear an aggregate. [SRJ24](https://github.com/tscircuit/dataset-srj24/blob/4adde71764520315816b37cd65780aaec898a71a/THIRD_PARTY_NOTICES.md) reuses 20 Antmicro inputs and six TI derivatives.
  The latter retain TI terms. [SRJ33](https://github.com/tscircuit/dataset-srj33-drc-failures/blob/026a78cb005ab33dde24f2db8fefbfd8d8efa614/LICENSE) licenses scripts and documentation only.
  [EasyGerber](https://github.com/EasyGerber/pcb-dataset-lite/blob/dea8b66c8ff778055fc1446fb277ff136223887e/README.md) retains per-board rights under a database licence. Do not count
  conversions, relaxed-rule failures or synthetic reroutes as additional board families.
- [AnalogGym](https://github.com/CODA-Team/AnalogGym/blob/0a9d1390ade361e2b4a2d33181e22367edbb8afc/AnalogGym/Amplifier/amp_spice_testbench/TB_Amplifier_ACDC.cir) loads external design and technology files. The [debug benchmark](https://github.com/NabilaTasnim-UIUC/circuit-debug-bench/blob/e71965946f5135097f39974ed65ca3765a5f4b90/README.md)
  copies upstream circuits and lacks a verified blanket grant. [Spicexplorer](https://github.com/MacAnalog/spicexplorer-release/blob/7932a92ff0b8ebe8b341271cdd7549fb378efeb3/LICENSE) has
  noncommercial terms. [BeyondDRC](https://huggingface.co/datasets/LiixT/BeyondDRC/blob/main/LICENSES/tasks/analog-design-bench/LICENSE)
  separates Apache software from noncommercial tasks. Exclude the tasks.
- The [SchGen card](https://huggingface.co/datasets/microsoft/SchGen_dataset) describes synthetic drafts.
  Its [repository](https://github.com/microsoft/schgen/blob/dbfdec5930da0c675961601acfbb0fe702309d58/README.md) identifies CC BY-SA source designs. The
  [KiCad netlist SFT card](https://huggingface.co/datasets/AbijahKaj/kicad-netlist-sft-dataset)
  retains upstream project terms. Neither card settles the input rights.

## Prompts and repairs

Three promising pairs for Phase BZ are the [cell monitor BOM](https://github.com/gerhardmalberg/bms-cmu-bq79616-hardware/blob/9aa976c289820253000bae025cf8e88dceaa9ef1/docs/generated/bom.csv), the
[dual buck BOM](https://github.com/devjamescollier/Dual-Channel_Embedded_Power_Supply_Board/blob/28c0d373279e8f39a8755ebc16b77757f787f8c9/Manufacturing/Assembly/BOM.csv) and the [ChargeBridge BOM](https://github.com/PionixPublic/cb-eval-board/blob/4b71526c811eeb8301a01fa5e46e48c1943d0da9/cb-eval-board/bom-devkit.csv) with their respective README
and linked sheets. We checked the headers and board paths. Keep these documents outside
the training list. After separate rights review, have an engineer express the required rails,
interfaces, current limits and unresolved choices. Reconcile designators, quantities and
do-not-populate entries against the captured revision. Hide reference placement and routing.

[PrimePCB](https://github.com/evolvent-ai/PrimePCB/blob/704cfebbe488686fcb76d6a3816875b93ba7a614/tasks/0001/instruction.md) has 50 briefs. Task 0001 supplies a 125 kHz RFID receiver specification,
an [input board](https://github.com/evolvent-ai/PrimePCB/blob/704cfebbe488686fcb76d6a3816875b93ba7a614/tasks/0001/environment/app/design.kicad_pcb) with zero straight segments, a [reference](https://github.com/evolvent-ai/PrimePCB/blob/704cfebbe488686fcb76d6a3816875b93ba7a614/tasks/0001/solution/reference.kicad_pcb) with 210 and
a [bench template](https://github.com/evolvent-ai/PrimePCB/blob/704cfebbe488686fcb76d6a3816875b93ba7a614/tasks/0001/tests/benches/case-nominal.cir). It tests layout of a fixed circuit. Check component and
external input provenance per task. [Copperbench](https://github.com/copperheadhq/copperbench/blob/caa87263f3c346981bf6d452a8679e08895ac0ed/NOTICE) has seven tasks on two active
fixture families. The [refusal](https://github.com/copperheadhq/copperbench/blob/caa87263f3c346981bf6d452a8679e08895ac0ed/tasks/do-tps5430-vout-3v3/task.json) and [accepted edit](https://github.com/copperheadhq/copperbench/blob/caa87263f3c346981bf6d452a8679e08895ac0ed/tasks/do-tps5430-vout-3v3-accepted/task.json) share a buck board
and differ in accepted constraints. Use their structure to test whether a model asks for
missing limits. Keep both benchmarks and answers outside training and sealed evaluation.

| Historical change | What the diff establishes |
|---|---|
| [10GbE board change](https://github.com/antmicro/oculink-10gbe-adapter/commit/f9c734120da582ffd208fc68f213b9b028ff0a29) | Only the PCB changed. Replay the parent and child under identical rules before calling this a fix. |
| [Same board, another DRC commit](https://github.com/antmicro/oculink-10gbe-adapter/commit/2386955828f8e45aad79175865ac1cc9c1ca99c3) | Only the project file changed. It adds courtyard exclusions. Reject this as a physical correction. |
| [Kria DRC change](https://github.com/antmicro/kria-k26-devboard/commit/2aea1aec0cd6429400db04bb79a7d50733a615fc) | Three sheets and the board changed together. Verify the netlist first. |
| [Pan-tilt ERC change](https://github.com/mitmedialab/generic-pan-tilt-pcb/commit/57cfa318d2e4d8cc87ca4acf1ba1a774ed82d5e5) | The inductor value text changed and ERC exclusions were added. Do not use the reported clean state as a preference label. |

These older commits are investigation leads only. Recheck both historical grants and hash
both snapshots independently. No verified human preference pair is claimed here.

## Expansion and qualification

1. **Item 625 and Tier 1.** Obtain a signed file list and separate permissions for capture,
   retrieval, evaluation, training and use. Link each fact to its board, sheet, pin and revision.
   Filter by family and permission before indexing. Test citation accuracy, retrieval at five,
   abstention on missing limits and revocation of every derived record.
2. **Tier 2.** On scratch copies, strip the target placement or copper before extracting features.
   Predict component ordering, congestion by tile and route order from the state before a decision.
   Use actual later conflicts as labels only. Compare against unchanged CPU and fixed heuristics.
   Require exact verification, independent connectivity and KiCad 10.0.9 DRC after refill and reload.
   Check one and many threads on the eight demos and 21 KRT boards before promotion.
3. **Tier 3 and Phase BZ.** Begin LoRA with reviewed topology explanations and dimensioned
   calculations. Train DPO only on same-spec alternatives with adjudicated outcomes.
   Require the target fault to clear with no new fault. Record model limits, solver convergence,
   error bounds and units. For prompt-to-board work, check the specification, graph, BOM,
   placement and route separately. An unsupported operating condition should elicit a question.
4. **Item 634.** Recruit a separate human panel and collect fresh, unpublished designs under
   explicit evaluation-only grants. As a planning target, reserve 30 families across at least
   ten domains per decision, plus a disjoint validation set. Include unknown cases. Freeze the
   sample size, metric, confidence rule and resource limits before opening the seal. Exclude
   all equivalents from prompts, retrieval and updates. No synthetic descendants in the seal.
   Retire the entire set after one decision. Public availability cannot establish absence from
   a base model's training data.
5. The [qualification gate](../../../tools/ai_model_qualify.py) requires at least five sealed
   families and no regression in correctness, citations or connectivity. With ties removed,
   five winning families against each control give 1/32, four give 1/16 and miss the 1/20 rule.
   Compare base, identical retrieval, current model and candidate. Enforce abstention, zero DRC
   and verifier success. Keep the prior model on a tie, uncertainty or failure.

## Parallel research record

All three runs used `parallel-cli research run --processor ultra --text` with the linked
input files. The reports preserve CLI Markdown with only line endings normalized to LF.
Hashes below are SHA-256 of the archived bytes. The reports supply leads. The pinned checks
above take precedence over their recommendations.

- [Antmicro and vendors](REPORT-01.md) with [prompt 01](PROMPT-01.txt)
  Run `trun_a9856c0370424028a1747058c5017bea`
  Prompt `288a93478d74807023f51ea8a0c61df8aae71a71cd1cb94dd00ed81d29b3cd26`
  Report `fd458831b1e4bc4dd67c2f8152b47ab24d9a56a1c587bc07643d78910cdb9b14`

- [Independent boards](REPORT-02.md) with [prompt 02](PROMPT-02.txt)
  Run `trun_a9856c037042402892c956f617888909`
  Prompt `7d763b460e3c4e5dbeba1138ab1f158617d806ac8b73baab9f6a9c3cf990905c`
  Report `2ee2e19dffaa9f6320771dfb810074124b5ae4836b9c567bf513c3020143a1c8`

- [Datasets and SPICE](REPORT-03.md) with [prompt 03](PROMPT-03.txt)
  Run `trun_a9856c0370424028aa897c0e17b0997c`
  Prompt `a878e93837adb86cf4321c243f4cca7d6227195ada3b13fa88d2729fcf0e5c3d`
  Report `724255372ce3ad2feb15b4537c75891391c00e7d019e8fab6a52dd87d3c7a842`
