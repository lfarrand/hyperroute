# Permissive Modern KiCad Hardware Families for Training Research

## Executive Summary

- **29 Antmicro design-family leads**: The table below identifies distinct board projects with both modern `.kicad_pcb` and `.kicad_sch` source paths and primary Apache-2.0 license text. These are **research leads, not 29 cleared training inputs**. Board grants are stronger evidence than a software badge alone. [1] [3]
- **High-speed and vision coverage is strong**: PCIe, Thunderbolt, MIPI CSI, HDMI, SDI, GMSL, FPGA, RISC-V, Ethernet, power and PoE are represented. Start with source-only board subsets, not repository-wide ingestion. [5] [29] [51]
- **CAN has an explicit board grant**: Antmicro’s STM32H7 Renode Reference Platform includes two CAN terminals and 100-Mbit/s Ethernet; its schematic identifies KiCad **10.0**, revision **1.1.2**. [43] [43] [65]
- **Robotics/TSN remains a gap**: The directly identified NXP TSN sensor hub is in your excluded family. Ordinary Ethernet boards must not be relabeled TSN; no additional fully verified permissive modern robotics/TSN board was established here. [88]
- **Independent ecosystems are not automatically cleared**: Espressif’s library has CC-BY-SA terms with a design exception; pico-ice has MIT text but needs board-specific scope and file verification; a community ESP32 carrier has an explicit CERN-OHL-P hardware grant. [80] [69] [73]
- **Weights are unresolved**: The checked grants permit forms of copying, modification and distribution, but do not expressly decide offline model training, memorization, or redistributable-weight treatment. Preserve provenance and obtain project-specific review before release. [12] [70]

## Antmicro candidate families

**The useful result is a source-path allowlist, not a blanket repository allowlist.** All rows below are owner-hosted Antmicro repositories. The proposed usable subset is the **original circuit topology, connectivity, placement and routing** in the named PCB, root schematic and its referenced schematic sheets, conditional on resolving embedded third-party assets. Exclude vendor models, datasheets, firmware, gateware, binaries, photos, logos and generated visual assets unless independently cleared. This limitation also applies when such material is embedded in a modern schematic or PCB rather than stored separately.

The evidence column links each row to the repository listing/README and to a passage of its separately fetched primary LICENSE. All 29 primary licenses are Apache-2.0; README hardware descriptions establish that these are board-design projects rather than software-only grants. The root source examples are **case-sensitive, repository-relative paths**. All were observed on `main`; an immutable commit was not established, so these are not reproducible release manifests. Where a header revision was inspected, it is identified as such, not assumed to describe every file.

“Modern schema” reports the file-format header rather than inventing an application-version claim. Two rows have modern file pairs but unresolved exact application versions. Counts exclude software aggregators, mirrors, fixture variants and the previously reviewed sources. CM4 Baseboard and Scalenode are different carrier designs with different purposes; OSM-L SoM and its carrier are electrically separate boards, not file-format variants. [25] [27] [53] [55]

| Owner/repository | Domain | KiCad / observed revision | Actual source examples | Grant, proposed subset and limitations | Primary evidence |
|---|---|---|---|---|---|
| antmicro/jetson-orin-baseboard | Vision, PCIe, PoE | 9.x | `jetson-orin-baseboard.kicad_pcb`<br>`jetson-orin-baseboard.kicad_sch` | Apache-2.0; Carrier only; no NVIDIA module IP | [1] [2] |
| antmicro/kria-k26-devboard | FPGA, CSI, PoE | 7 | `kria-k26-devboard.kicad_pcb`<br>`kria-k26-devboard.kicad_sch` | Apache-2.0; Carrier only; exclude lib/3d-models | [3] [4] |
| antmicro/polarfire-som | RISC-V, FPGA, PCIe, CSI | 7 | `polarfire-som.kicad_pcb`<br>`polarfire-som.kicad_sch` | Apache-2.0; PCB design only; no FPGA or wireless vendor IP | [5] [6] |
| antmicro/com-express-7-baseboard | 10GbE, PCIe, backplane | 9.0; rev 1.1.2 | `com-express-7-baseboard.kicad_pcb`<br>`com-express-7-baseboard.kicad_sch` | Apache-2.0; Carrier; no COM module internals | [7] [8] |
| antmicro/kintex-410t-devboard | FPGA, FMC+, HDMI, Ethernet | 7 | `k410t-devboard.kicad_pcb`<br>`k410t-devboard.kicad_sch` | Apache-2.0; PCB only; no FPGA IP | [9] |
| antmicro/gmsl-serializer | Vision, CSI, GMSL2, power over coax | 8 | `gmsl-serializer.kicad_pcb`<br>`gmsl-serializer.kicad_sch` | Apache-2.0; Serializer board, not vendor device IP | [11] [12] |
| antmicro/gmsl-deserializer | Vision, GMSL2, CSI, power over coax | 8 | `gmsl-deserializer.kicad_pcb`<br>`gmsl-deserializer.kicad_sch` | Apache-2.0; Deserializer board; PoC is not PoE | [13] [14] |
| antmicro/hdmi-mipi-bridge | HDMI to CSI | Modern schema 20230121; rev 1.3.2 | `antmicro-hdmi-mipi-bridge-hw.kicad_pcb`<br>`antmicro-hdmi-mipi-bridge-hw.kicad_sch` | Apache-2.0; Exclude external firmware and models | [15] |
| antmicro/ov9281-camera-board | Dual global-shutter vision, CSI | 6.x | `ov9281-dual-camera-board.kicad_pcb`<br>`ov9281-dual-camera-board.kicad_sch` | Apache-2.0; Board only; no sensor IP | [17] |
| antmicro/ov5640-dual-camera-board | Dual RGB vision, CSI | Modern schema 20211123; rev 1.3.1 | `OV5640-dual-camera-board.kicad_pcb`<br>`OV5640-dual-camera-board.kicad_sch` | Apache-2.0; Exclude lib/3d-models | [19] [20] |
| antmicro/cvbs-mipi-bridge | Composite video to CSI, ADI ecosystem | Modern files; exact version unresolved | `cvbs-mipi-bridge.kicad_pcb`<br>`cvbs-mipi-bridge.kicad_sch` | Apache-2.0; Explicit Antmicro board grant; no ADI model grant | [21] |
| antmicro/framos-csi-adapter | Vision, CSI adapter | Modern schema 20230121; rev 1.1.2 | `framos-csi-adapter.kicad_pcb`<br>`framos-csi-adapter.kicad_sch` | Apache-2.0; Exclude lib/3d-models; no camera module internals | [23] [24] |
| antmicro/cm4-baseboard | Raspberry Pi, PCIe, HDMI, PoE | 9.x | `cm4-baseboard.kicad_pcb`<br>`cm4-baseboard.kicad_sch` | Apache-2.0; CM4/CM5 compatibility differs; carrier only | [25] [26] |
| antmicro/scalenode-cm4-baseboard | Raspberry Pi cluster, NVMe, PoE | Modern schema 20230121; rev 1.1.3 | `scalenode-cm4-baseboard.kicad_pcb`<br>`scalenode-cm4-baseboard.kicad_sch` | Apache-2.0; Separate cluster carrier; exclude lib/3d-models | [27] [28] |
| antmicro/thunderbolt-pcie-adapter | Thunderbolt 3, PCIe Gen3 x4 | 7.x | `thunderbolt-pcie-adapter.kicad_pcb`<br>`thunderbolt-pcie-adapter.kicad_sch` | Apache-2.0; Exclude controller firmware and vendor IP | [29] [30] |
| antmicro/oculink-pcie-adapter | OCuLink, PCIe, USB-PD | 9.x | `oculink-to-pcie-adapter.kicad_pcb`<br>`oculink-to-pcie-adapter.kicad_sch` | Apache-2.0; Verify cable pin mapping; adapter only | [31] [32] |
| antmicro/d1600e-psu-breakout | Power, PSU breakout, switching | Modern schema 20230121; rev 1.4.3 | `d1600e-psu-breakout-board.kicad_pcb`<br>`d1600e-psu-breakout-board.kicad_sch` | Apache-2.0; Breakout, not Dell PSU design | [33] [34] |
| antmicro/arvsom | RISC-V, LPDDR4, CSI, Ethernet | Modern files; exact version unresolved | `arvsom.kicad_pcb`<br>`arvsom.kicad_sch` | Apache-2.0; Work in progress; exclude lib/3d-models | [35] [36] |
| antmicro/ecp5-dc-scm | Lattice FPGA, BMC, Ethernet, PCIe | Modern schema 20230121; rev 1.2.1 | `ecp5-dc-scm.kicad_pcb`<br>`ecp5-dc-scm.kicad_sch` | Apache-2.0; Work in progress; no gateware or RoT IP | [37] [38] |
| antmicro/lpddr4-test-board | FPGA, LPDDR4 high-speed memory | 9.x | `lpddr4-test-board.kicad_pcb`<br>`lpddr4-test-board.kicad_sch` | Apache-2.0; Board sources only; exclude linked gateware | [39] [40] |
| antmicro/m2-smart-iot-module | Nordic radio, M.2, PCIe–USB | 10.0; rev 1.2.9 | `m2-smart-iot-module.kicad_pcb`<br>`m2-smart-iot-module.kicad_sch` | Apache-2.0; No Coral models, firmware or Nordic SDK | [41] [42] |
| antmicro/stm32h7-renode-reference-platform | CAN, Ethernet, sensors, ST ecosystem | 10.0; rev 1.1.2 | `stm32h7-renode-reference-platform.kicad_pcb`<br>`stm32h7-renode-reference-platform.kicad_sch` | Apache-2.0; Explicit Antmicro hardware grant; no ST vendor IP | [43] [44] |
| antmicro/programmable-led-panel | Lattice FPGA, RP2040, video testing | 9.x | `led-panel.kicad_pcb`<br>`led-panel.kicad_sch` | Apache-2.0; Board only; no firmware bundled into subset | [45] [46] |
| antmicro/dc-scm-breakout-board | PCIe, OCuLink, BMC debug | 9.x | `dc-scm-breakout-board.kicad_pcb`<br>`dc-scm-breakout-board.kicad_sch` | Apache-2.0; Breakout board, not attached SCM design | [47] [48] |
| antmicro/ict-baseboard | Test automation, ADC, USB debug | 9.x | `ict-baseboard.kicad_pcb`<br>`ict-baseboard.kicad_sch` | Apache-2.0; Baseboard only; ICT fixtures not extra counts | [49] [50] |
| antmicro/sdi-mipi-video-converter-hw | SDI, CSI, Lattice CrossLink-NX | 9.x | `sdi-mipi-video-converter.kicad_pcb`<br>`sdi-mipi-video-converter.kicad_sch` | Apache-2.0; Hardware repo only; exclude Linux and FPGA submodules | [51] |
| antmicro/dc-scm-osm-l-carrier-card | Ethernet, eSPI, OSM-L carrier | 9.x | `bmc-reference-carrier-board.kicad_pcb`<br>`bmc-reference-carrier-board.kicad_sch` | Apache-2.0; Separate carrier; exclude attached SoM IP | [53] [54] |
| antmicro/osm-l-bmc-som | Lattice FPGA, NXP i.MX943, high-speed IO | 9.x | `bmc-reference-osm.kicad_pcb`<br>`bmc-reference-osm.kicad_sch` | Apache-2.0; Alias/rename uncertainty; count once | [55] [56] |
| antmicro/rdimm-ddr5-tester | FPGA, DDR5 high-speed memory | 9.0; rev 2.2.0 | `data-center-rdimm-ddr5-tester.kicad_pcb`<br>`data-center-rdimm-ddr5-tester.kicad_sch` | Apache-2.0; Exclude assets/si and linked gateware/models | [57] [58] |

**Coverage interpretation:** PoE is explicitly present on Jetson Orin, Kria and CM4-class carriers; GMSL power-over-coax is a different technology and is not counted as PoE. The two SDI top-level software/documentation aggregators are not additional families. Only the CrossLink-NX hardware repository is counted in the table. The older SDI bridge hardware also has a modern file pair, but it is not needed to inflate this count. [1] [3] [11] [95] [87]

## Independent semiconductor ecosystems

**One additional community board has the clearest checked hardware-specific grant; the other leads remain conditional or excluded.** This check does not imply vendor endorsement. Independent semiconductor ecosystems include community designs using those chips, not only semiconductor-owned repositories.

| Ecosystem / direct repository | Domain and source evidence | Primary grant / data terms | Disposition and limitations |
|---|---|---|---|
| Espressif: Emirfs/esp32-c6-n4-devkit | KiCad **10**; `esp32_c6_n4_devkit.kicad_pcb` and `esp32_c6_n4_devkit.kicad_sch` | LICENSE is CERN-OHL-P-2.0; README explicitly covers hardware | **Conditional source-only lead.** Simple carrier, not ESP32 module internals. README warns **no Edge.Cuts outline** and calls for ERC/DRC; do not label fabrication-ready. Nested/embedded provenance still needs a complete audit. [73] [73] [70] |
| Raspberry Pi: tommy-gilligan/RP2040-minimal-design | KiCad 7+ adaptation; `RP2040_minimal.kicad_pcb`, `RP2040_minimal.kicad_sch` | LICENSE.txt: BSD-3-Clause | **Hold for upstream-chain review.** README attributes Raspberry Pi’s Minimal Design archive. The license text has no filled-in copyright attribution before its conditions. Count the adaptation and upstream design as one family, not independent originals. [82] [82] [71] |
| Lattice / Raspberry Pi: tinyvision-ai-inc/pico-ice | RP2040 + iCE40UP5K; `Board/Rev0/` through `Board/Rev3/` exist | LICENSE: MIT, tinyVision.ai 2023 | **Unresolved, not admitted.** README says open KiCad schematic/layout, but a matching modern file pair and revision-specific nested licenses were not verified. MIT software wording plus OSHWA certification is insufficient by itself. All revisions count once. [85] [96] [69] |
| Nordic / Raspberry Pi: GEIGEIGEIST/TOTEM | XIAO BLE or RP2040 carrier; `PCB/` and separate firmware trees | LICENSE.md: CERN-OHL-P-2.0 | **Unresolved board lead.** Exact modern schematic/PCB pair not verified. Do not ingest QMK/ZMK firmware under the hardware license. [83] [83] [72] |
| Nordic: antmicro/m2-smart-iot-module | nRF52840, PCIe–USB and Coral; modern pair in main table | Explicit Antmicro Apache-2.0 board project | **Counted once above**, not an independent vendor grant. No grant inferred for Nordic SDK, Coral models or module internals. [41] [41] [64] |
| NXP Robotics: NXP-Robotics/MR-NAVQ95 | Vehicle computer; `Design-files/`, schematic revisions A/B | `LICENSE-NOTE.txt` listed but its text was unavailable; checked Legal Disclaimer.txt only disclaims warranties | **Unresolved rights and format.** No verified permissive hardware grant or modern file pair; disclaimer is not permission. Board described as proof of concept, unsupported by NXP. [97] [97] [74] |
| NXP Robotics: NXP-Robotics/MR-KICAD-LIB | Symbols, footprints, 3D models; not a board family | No license shown in the inspected root inventory | **Do not admit.** No verified grant; library is not a substitute for paired board sources. [89] |
| Silicon Labs: Miceuz/ble-soil-moisture-sensor | BGM111 design; `ble-soil-moisture-sensor.kicad_pcb` and legacy `.sch` | Root shows Apache label, but primary grant text not checked | **Fails modern-pair gate** in the inspected tree; firmware and 3D models also separate review items. No Silicon Labs ecosystem board fully verified for this shortlist. [81] [81] |
| Espressif official: espressif/kicad-libraries | KiCad **10** component library, not full board projects | LICENSE.md: CC-BY-SA-4.0 with design-use exception | **Exclude library ingestion** under your CC-BY-SA rule. Exception for electronic designs is not an explicit ML-training/weights grant. [84] [84] [80] |
| Espressif: OLIMEX/ESP32-P4-DevKit | RISC-V / MIPI development board | README explicitly assigns hardware CERN-OHL-S, software GPLv3 and documentation CC-BY-SA | **Exclude**, independently of technical suitability. [90] |

**TI/ST/ADI/Infineon boundary:** The main table includes explicit Antmicro board grants for designs using ST and ADI parts, and other boards may contain TI or Infineon components. Those are grants for Antmicro’s board work, **not** grants to semiconductor reference-design packages, simulation models, FPGA IP or SDKs. No extra TI/ST/ADI/Infineon-owned design family is admitted on the strength of a product page, certification or software license. The requested independent-vendor expansion therefore remains incomplete rather than silently assumed permissive. [21] [43] [43]

## Rights conflicts and exclusions

**No row should be treated as fully cleared for raw, redistributable training data or weights.** The main table meets the repository-level board-grant and modern-pair discovery gates, but not a complete recursive rights audit. In particular, the checked root licenses do not establish that every embedded symbol, footprint or imported graphic originated with the repository owner. Removing a `lib/` directory does not remove cached symbols inside `.kicad_sch` or embedded footprints inside `.kicad_pcb`.

Use a four-gate review: **identity and deduplication → format and revision → rights scope → training/release approval**. This avoids equating a permissive root license with the rights to every byte.

| Conflict / exclusion | Evidence and consequence | Treatment |
|---|---|---|
| Nested 3D assets | Kria, OV5640, FRAMOS, Scalenode and ARVSOM have `lib/3d-models/`; the inspected directory roots do not establish per-model provenance | Exclude models and model-derived renders. Complete recursive notices audit before admitting raw CAD. [75] [76] [77] [78] [79] |
| Cached component rights | FRAMOS schematic includes Apache-2.0 component properties, but that is not a full inventory of every sheet and embedded asset | Useful positive evidence, not blanket clearance. Preserve only verified originals or independently cleared components. [59] |
| Software aggregators | `sdi-mipi-video-converter` and `sdi-mipi-bridge` contain hardware, FPGA and Linux submodules | Follow each hardware grant separately; never inherit Apache permission across all submodules. Do not double-count wrapper and hardware. [95] [98] |
| Legacy designs despite permissive badges | Alvium example has `.pro`/`.sch`; FMC-to-SATA likewise has legacy `.sch`; DC-SCM RoT jumper README identifies KiCad **5.1.9** | Exclude these inspected revisions from modern 6–10 paired-source count. A third-party conversion is not another family. [86] [94] [92] |
| Reciprocal hardware | HALPI2 explicitly uses CERN-OHL-S v2; OLIMEX P4 also uses strongly reciprocal hardware terms | Exclude per your policy, even though commercial use may otherwise be allowed by those licenses. [91] [91] [90] |
| Unsupported TSN inference | Ethernet or a 10GbE port alone does not establish TSN; the identified NXP node belongs to the excluded hub family | Mark TSN/robotics coverage unresolved; do not reintroduce it via CogniPilot or renamed/mirrored ESC repositories. [88] [93] |
| Repository identity disagreement | One indexed OSM-L result calls the repository `lattice-nxp-osm-l-som`; the directly fetched page identifies `osm-l-bmc-som`, with the same BMC source basename | Keep one family; resolve canonical destination and pin a commit before ingestion. [55] [55] |
| Training/data terms | Checked Apache and CERN license passages address copying, modification and distribution, not an explicit training dataset or weight-release policy | No separate affirmative ML/data grant verified. Do not interpret silence as legal assurance. [12] [70] |

Apache-2.0 also requires preserving applicable notices, providing the license and marking modifications when its redistribution conditions apply; it does not grant general trademark rights. Retain a source/NOTICE manifest even if the final distribution is only weights, while obtaining advice on whether and how those obligations apply to that output. These are risk-management recommendations, not a conclusion that weights necessarily are derivative works. [18] [2] [12]

## Synthesis

**Prioritize the 29 Antmicro leads for a controlled, source-only pilot; do not certify a 29-family cleared corpus.** Across technical diversity, rights evidence and provenance completeness, Antmicro is the strongest collection here: it offers broad high-speed/vision coverage, explicit board-project Apache grants and concrete modern source pairs. The independent ecosystem candidates add useful variety, but most currently have weaker format, scope or upstream-chain evidence.

Recommended order:

1. **Pilot technically diverse original board content:** Jetson Orin carrier, Kria carrier, PolarFire SoM, Thunderbolt adapter, GMSL pair, CrossLink-NX SDI converter, STM32H7 CAN platform and D1600E breakout. These cover substantially different electrical structures without counting revisions or wrappers as fresh families. [1] [3] [51]
2. **Resolve rights before raw ingestion:** For each candidate pin one commit, preserve README/LICENSE/NOTICE and nested notices, enumerate every schematic sheet and embedded library object, and record upstream source and license per asset. Quarantine any unresolved object and any mixed upstream file; topology-only extraction should not be assumed to eliminate copyright or database-right concerns. The observed nested model directories make repository-wide ingestion particularly inappropriate. [75] [79]
3. **Expand independent ecosystems selectively:** The ESP32-C6 community carrier has an explicit permissive hardware grant but needs technical-quality checks. Pico-ice and the RP2040 adaptation need stronger board-specific or upstream-chain verification. Keep Silicon Labs, independent NXP Robotics, and a new permissible TSN/robotics family as open research gaps, not counted successes. [73] [69] [71]
4. **Gate public weights separately:** Review retention, memorization, output similarity, notices and release packaging against the actual admitted subset. No checked primary text supplies a specific assurance that commercial offline training and freely redistributable weights are authorized in every relevant jurisdiction. [12] [70]

**Bottom line:** This is a useful **29-family Antmicro discovery shortlist**, plus a separately graded independent-ecosystem check. It does **not** fully satisfy a stricter requirement for 25 recursively audited, rights-cleared modern families spanning every requested domain: robotics/TSN, immutable revision manifests, complete nested provenance, and training/weight-specific approval remain unresolved. None of the explicitly excluded sources or their mirrors is counted.

## References

1. *GitHub - antmicro/jetson-orin-baseboard: Baseboard targetting the NVIDIA Jetson Orin Nano and Jetson Orin NX · GitHub*. https://github.com/antmicro/jetson-orin-baseboard
2. *jetson-orin-baseboard/LICENSE at main · antmicro/jetson-orin-baseboard · GitHub*. https://github.com/antmicro/jetson-orin-baseboard/blob/main/LICENSE
3. *GitHub - antmicro/kria-k26-devboard: Open source AMD Xilinx Kria UltraScale+ SoM baseboard · GitHub*. https://github.com/antmicro/kria-k26-devboard
4. *kria-k26-devboard/LICENSE at main · antmicro/kria-k26-devboard · GitHub*. https://github.com/antmicro/kria-k26-devboard/blob/main/LICENSE
5. *GitHub - antmicro/polarfire-som: System on Module based on Microchip PolarFire MPFS250T SoC · GitHub*. https://github.com/antmicro/polarfire-som
6. *polarfire-som/LICENSE at main · antmicro/polarfire-som · GitHub*. https://github.com/antmicro/polarfire-som/blob/main/LICENSE
7. *GitHub - antmicro/com-express-7-baseboard · GitHub*. https://github.com/antmicro/com-express-7-baseboard
8. *com-express-7-baseboard/LICENSE at main · antmicro/com-express-7-baseboard · GitHub*. https://github.com/antmicro/com-express-7-baseboard/blob/main/LICENSE
9. *GitHub - antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard
10. *kintex-410t-devboard/LICENSE at main · antmicro/kintex-410t-devboard · GitHub*. https://github.com/antmicro/kintex-410t-devboard/blob/main/LICENSE
11. *GitHub - antmicro/gmsl-serializer: Experimental GMSL2 serializer board compatible with Antmicro MIPI CSI video accessories · GitHub*. https://github.com/antmicro/gmsl-serializer
12. *gmsl-serializer/LICENSE at main · antmicro/gmsl-serializer · GitHub*. https://github.com/antmicro/gmsl-serializer/blob/main/LICENSE
13. *GitHub - antmicro/gmsl-deserializer: GMSL2 deserializer with MIPI CSI-2 output · GitHub*. https://github.com/antmicro/gmsl-deserializer
14. *gmsl-deserializer/LICENSE at main · antmicro/gmsl-deserializer · GitHub*. https://github.com/antmicro/gmsl-deserializer/blob/main/LICENSE
15. *GitHub - antmicro/hdmi-mipi-bridge: Antmicro's open hardware HDMI into MIPI CSI-2 converter · GitHub*. https://github.com/antmicro/hdmi-mipi-bridge
16. *hdmi-mipi-bridge/LICENSE at main · antmicro/hdmi-mipi-bridge · GitHub*. https://github.com/antmicro/hdmi-mipi-bridge/blob/main/LICENSE
17. *GitHub - antmicro/ov9281-camera-board: Camera board with a pair of OmniVision OV9281 sensors · GitHub*. https://github.com/antmicro/ov9281-camera-board
18. *ov9281-camera-board/LICENSE at main · antmicro/ov9281-camera-board · GitHub*. https://github.com/antmicro/ov9281-camera-board/blob/main/LICENSE
19. *GitHub - antmicro/ov5640-dual-camera-board · GitHub*. https://github.com/antmicro/ov5640-dual-camera-board
20. *ov5640-dual-camera-board/LICENSE at main · antmicro/ov5640-dual-camera-board · GitHub*. https://github.com/antmicro/ov5640-dual-camera-board/blob/main/LICENSE
21. *GitHub - antmicro/cvbs-mipi-bridge · GitHub*. https://github.com/antmicro/cvbs-mipi-bridge
22. *cvbs-mipi-bridge/LICENSE at main · antmicro/cvbs-mipi-bridge · GitHub*. https://github.com/antmicro/cvbs-mipi-bridge/blob/main/LICENSE
23. *GitHub - antmicro/framos-csi-adapter · GitHub*. https://github.com/antmicro/framos-csi-adapter
24. *framos-csi-adapter/LICENSE at main · antmicro/framos-csi-adapter · GitHub*. https://github.com/antmicro/framos-csi-adapter/blob/main/LICENSE
25. *GitHub - antmicro/cm4-baseboard: Experimental baseboard supporting System on Modules with Raspberry Pi CM4/CM5 pinout · GitHub*. https://github.com/antmicro/cm4-baseboard
26. *cm4-baseboard/LICENSE at main · antmicro/cm4-baseboard · GitHub*. https://github.com/antmicro/cm4-baseboard/blob/main/LICENSE
27. *GitHub - antmicro/scalenode-cm4-baseboard: Baseboard for Raspberry Pi 4 Compute Module optimized for clustering · GitHub*. https://github.com/antmicro/scalenode-cm4-baseboard
28. *scalenode-cm4-baseboard/LICENSE at main · antmicro/scalenode-cm4-baseboard · GitHub*. https://github.com/antmicro/scalenode-cm4-baseboard/blob/main/LICENSE
29. *GitHub - antmicro/thunderbolt-pcie-adapter · GitHub*. https://github.com/antmicro/thunderbolt-pcie-adapter
30. *thunderbolt-pcie-adapter/LICENSE at main · antmicro/thunderbolt-pcie-adapter · GitHub*. https://github.com/antmicro/thunderbolt-pcie-adapter/blob/main/LICENSE
31. *GitHub - antmicro/oculink-pcie-adapter: PCB design which converts an OCuLink connector into x16 PCIe slot · GitHub*. https://github.com/antmicro/oculink-pcie-adapter
32. *oculink-pcie-adapter/LICENSE at main · antmicro/oculink-pcie-adapter · GitHub*. https://github.com/antmicro/oculink-pcie-adapter/blob/main/LICENSE
33. *GitHub - antmicro/d1600e-psu-breakout: Breakout board for DELL D1600E-S0 Power Supply Unit · GitHub*. https://github.com/antmicro/d1600e-psu-breakout
34. *d1600e-psu-breakout/LICENSE at main · antmicro/d1600e-psu-breakout · GitHub*. https://github.com/antmicro/d1600e-psu-breakout/blob/main/LICENSE
35. *GitHub - antmicro/arvsom: System on Module based on StarFive 71x0 SoC. · GitHub*. https://github.com/antmicro/arvsom
36. *arvsom/LICENSE at main · antmicro/arvsom · GitHub*. https://github.com/antmicro/arvsom/blob/main/LICENSE
37. *GitHub - antmicro/ecp5-dc-scm: Experimental Lattice ECP5-driven Data Center Security Communication Module · GitHub*. https://github.com/antmicro/ecp5-dc-scm
38. *ecp5-dc-scm/LICENSE at main · antmicro/ecp5-dc-scm · GitHub*. https://github.com/antmicro/ecp5-dc-scm/blob/main/LICENSE
39. *GitHub - antmicro/lpddr4-test-board: Experimental development board interfacing Xilinx Kintex-7 FPGA with LPDDR4 SDRAM · GitHub*. https://github.com/antmicro/lpddr4-test-board
40. *lpddr4-test-board/LICENSE at main · antmicro/lpddr4-test-board · GitHub*. https://github.com/antmicro/lpddr4-test-board/blob/main/LICENSE
41. *GitHub - antmicro/m2-smart-iot-module: https://antmicro.com/blog/2021/08/open-hardware-smart-m2-radio-module-for-iot/ · GitHub*. https://github.com/antmicro/m2-smart-iot-module
42. *m2-smart-iot-module/LICENSE at main · antmicro/m2-smart-iot-module · GitHub*. https://github.com/antmicro/m2-smart-iot-module/blob/main/LICENSE
43. *GitHub - antmicro/stm32h7-renode-reference-platform: https://antmicro.com/blog/2026/07/stm32h7-renode-reference-platform · GitHub*. https://github.com/antmicro/stm32h7-renode-reference-platform
44. *stm32h7-renode-reference-platform/LICENSE at main · antmicro/stm32h7-renode-reference-platform · GitHub*. https://github.com/antmicro/stm32h7-renode-reference-platform/blob/main/LICENSE
45. *GitHub - antmicro/programmable-led-panel: LED matrix controlled with iCE40 FPGA or RP2040 MCU for benchmarking and integration of video systems · GitHub*. https://github.com/antmicro/programmable-led-panel
46. *programmable-led-panel/LICENSE at main · antmicro/programmable-led-panel · GitHub*. https://github.com/antmicro/programmable-led-panel/blob/main/LICENSE
47. *GitHub - antmicro/dc-scm-breakout-board · GitHub*. https://github.com/antmicro/dc-scm-breakout-board
48. *dc-scm-breakout-board/LICENSE at main · antmicro/dc-scm-breakout-board · GitHub*. https://github.com/antmicro/dc-scm-breakout-board/blob/main/LICENSE
49. *GitHub - antmicro/ict-baseboard: PCB design for implementing In-Circuit Testing of other PCBs via an USB-enabled host · GitHub*. https://github.com/antmicro/ict-baseboard
50. *ict-baseboard/LICENSE at main · antmicro/ict-baseboard · GitHub*. https://github.com/antmicro/ict-baseboard/blob/main/LICENSE
51. *GitHub - antmicro/sdi-mipi-video-converter-hw: Video converter based on Lattice CrossLink-NX · GitHub*. https://github.com/antmicro/sdi-mipi-video-converter-hw
52. *sdi-mipi-video-converter-hw/LICENSE at main · antmicro/sdi-mipi-video-converter-hw · GitHub*. https://github.com/antmicro/sdi-mipi-video-converter-hw/blob/main/LICENSE
53. *GitHub - antmicro/dc-scm-osm-l-carrier-card: DC-SCM Card supporting OSM-L System on Modules · GitHub*. https://github.com/antmicro/dc-scm-osm-l-carrier-card
54. *dc-scm-osm-l-carrier-card/LICENSE at main · antmicro/dc-scm-osm-l-carrier-card · GitHub*. https://github.com/antmicro/dc-scm-osm-l-carrier-card/blob/main/LICENSE
55. *GitHub - antmicro/osm-l-bmc-som: System on Module in OSM-L form factor · GitHub*. https://github.com/antmicro/osm-l-bmc-som
56. *osm-l-bmc-som/LICENSE at main · antmicro/osm-l-bmc-som · GitHub*. https://github.com/antmicro/osm-l-bmc-som/blob/main/LICENSE
57. *GitHub - antmicro/rdimm-ddr5-tester: FPGA-based DRAM tester supporting RDIMM DDR5 memories · GitHub*. https://github.com/antmicro/rdimm-ddr5-tester
58. *rdimm-ddr5-tester/LICENSE at main · antmicro/rdimm-ddr5-tester · GitHub*. https://github.com/antmicro/rdimm-ddr5-tester/blob/main/LICENSE
59. *framos-csi-adapter/framos-csi-adapter.kicad_sch at main · antmicro/framos-csi-adapter · GitHub*. https://github.com/antmicro/framos-csi-adapter/blob/main/framos-csi-adapter.kicad_sch
60. *scalenode-cm4-baseboard/scalenode-cm4-baseboard.kicad_sch at main · antmicro/scalenode-cm4-baseboard · GitHub*. https://github.com/antmicro/scalenode-cm4-baseboard/blob/main/scalenode-cm4-baseboard.kicad_sch
61. *hdmi-mipi-bridge/antmicro-hdmi-mipi-bridge-hw.kicad_sch at main · antmicro/hdmi-mipi-bridge · GitHub*. https://github.com/antmicro/hdmi-mipi-bridge/blob/main/antmicro-hdmi-mipi-bridge-hw.kicad_sch
62. *ov5640-dual-camera-board/OV5640-dual-camera-board.kicad_sch at main · antmicro/ov5640-dual-camera-board · GitHub*. https://github.com/antmicro/ov5640-dual-camera-board/blob/main/OV5640-dual-camera-board.kicad_sch
63. *d1600e-psu-breakout/d1600e-psu-breakout-board.kicad_sch at main · antmicro/d1600e-psu-breakout · GitHub*. https://github.com/antmicro/d1600e-psu-breakout/blob/main/d1600e-psu-breakout-board.kicad_sch
64. *m2-smart-iot-module/m2-smart-iot-module.kicad_sch at main · antmicro/m2-smart-iot-module · GitHub*. https://github.com/antmicro/m2-smart-iot-module/blob/main/m2-smart-iot-module.kicad_sch
65. *stm32h7-renode-reference-platform/stm32h7-renode-reference-platform.kicad_sch at main · antmicro/stm32h7-renode-reference-platform · GitHub*. https://github.com/antmicro/stm32h7-renode-reference-platform/blob/main/stm32h7-renode-reference-platform.kicad_sch
66. *ecp5-dc-scm/ecp5-dc-scm.kicad_sch at main · antmicro/ecp5-dc-scm · GitHub*. https://github.com/antmicro/ecp5-dc-scm/blob/main/ecp5-dc-scm.kicad_sch
67. *com-express-7-baseboard/com-express-7-baseboard.kicad_sch at main · antmicro/com-express-7-baseboard · GitHub*. https://github.com/antmicro/com-express-7-baseboard/blob/main/com-express-7-baseboard.kicad_sch
68. *rdimm-ddr5-tester/data-center-rdimm-ddr5-tester.kicad_sch at main · antmicro/rdimm-ddr5-tester · GitHub*. https://github.com/antmicro/rdimm-ddr5-tester/blob/main/data-center-rdimm-ddr5-tester.kicad_sch
69. *pico-ice/LICENSE at main · tinyvision-ai-inc/pico-ice · GitHub*. https://github.com/tinyvision-ai-inc/pico-ice/blob/main/LICENSE
70. *esp32-c6-n4-devkit/LICENSE at main · Emirfs/esp32-c6-n4-devkit · GitHub*. https://github.com/Emirfs/esp32-c6-n4-devkit/blob/main/LICENSE
71. *RP2040-minimal-design/LICENSE.txt at main · tommy-gilligan/RP2040-minimal-design · GitHub*. https://github.com/tommy-gilligan/RP2040-minimal-design/blob/main/LICENSE.txt
72. *TOTEM/LICENSE.md at main · GEIGEIGEIST/TOTEM · GitHub*. https://github.com/GEIGEIGEIST/TOTEM/blob/main/LICENSE.md
73. *GitHub - Emirfs/esp32-c6-n4-devkit: KiCad carrier board that breaks out a 1.27 mm-pitch ESP32-C6 N4 module to breadboard-friendly 2.54 mm headers (open hardware, CERN-OHL-P) · GitHub*. https://github.com/Emirfs/esp32-c6-n4-devkit
74. *MR-NAVQ95/Legal Disclaimer.txt at main · NXP-Robotics/MR-NAVQ95 · GitHub*. https://github.com/NXP-Robotics/MR-NAVQ95/blob/main/Legal%20Disclaimer.txt
75. *kria-k26-devboard/lib at main · antmicro/kria-k26-devboard · GitHub*. https://github.com/antmicro/kria-k26-devboard/tree/main/lib
76. *ov5640-dual-camera-board/lib at main · antmicro/ov5640-dual-camera-board · GitHub*. https://github.com/antmicro/ov5640-dual-camera-board/tree/main/lib
77. *framos-csi-adapter/lib at main · antmicro/framos-csi-adapter · GitHub*. https://github.com/antmicro/framos-csi-adapter/tree/main/lib
78. *scalenode-cm4-baseboard/lib at main · antmicro/scalenode-cm4-baseboard · GitHub*. https://github.com/antmicro/scalenode-cm4-baseboard/tree/main/lib
79. *arvsom/lib at main · antmicro/arvsom · GitHub*. https://github.com/antmicro/arvsom/tree/main/lib
80. *espressif/kicad-libraries/LICENSE.md*. https://github.com/espressif/kicad-libraries/blob/main/LICENSE.md
81. *GitHub - Miceuz/ble-soil-moisture-sensor: Bluetooth Low Energy - based soil moisture sensor · GitHub*. https://github.com/Miceuz/ble-soil-moisture-sensor
82. *GitHub - tommy-gilligan/RP2040-minimal-design: Raspberry Pi's RP2040 Minimal Design Example Updated for KiCAD 7+JLCPCB · GitHub*. https://github.com/tommy-gilligan/RP2040-minimal-design
83. *GitHub - GEIGEIGEIST/TOTEM: TOTEM is a 38 keys column-staggered split keyboard. It meant to be used with a SEEED XIAO BLE or RP2040 · GitHub*. https://github.com/GEIGEIGEIST/TOTEM
84. *GitHub - espressif/kicad-libraries: KiCad libraries for Espressif SoCs, modules, and DevKits. · GitHub*. https://github.com/espressif/kicad-libraries
85. *GitHub - tinyvision-ai-inc/pico-ice: Raspberry Pi PICO board + Lattice iCE40 FPGA's · GitHub*. https://github.com/tinyvision-ai-inc/pico-ice
86. *alvium-flexible-csi-adapter/100mm-single-same-side at main · antmicro/alvium-flexible-csi-adapter · GitHub*. https://github.com/antmicro/alvium-flexible-csi-adapter/tree/main/100mm-single-same-side
87. *GitHub - antmicro/sdi-mipi-bridge-hw: Antmicro's open hardware 3G SDI into MIPI CSI-2 converter · GitHub*. https://github.com/antmicro/sdi-mipi-bridge-hw
88. *robotics-docs/platforms/mr-mcxn-t1/overview.md at robotics-0.7.0 · NXP-Robotics/robotics-docs · GitHub*. https://github.com/NXP-Robotics/robotics-docs/blob/robotics-0.7.0/platforms/mr-mcxn-t1/overview.md
89. *GitHub - NXP-Robotics/MR-KICAD-LIB: Mobile Robotics Kicad Library · GitHub*. https://github.com/NXP-Robotics/MR-KICAD-LIB
90. *GitHub - OLIMEX/ESP32-P4-DevKit: Development board for ESP32-P4 Dual core RISCV processor from Espressif · GitHub*. https://github.com/OLIMEX/ESP32-P4-DevKit
91. *GitHub - hatlabs/HALPI2-hardware: Hat Labs Pi Carrier Board 2 design files · GitHub*. https://github.com/hatlabs/HALPI2-hardware
92. *GitHub - antmicro/dc-scm-rot-jumper-card: A simple jumper board which connects selected QSPI memories to the FPGA configuration interface on Antmicro's Experimental DC-SCM card. · GitHub*. https://github.com/antmicro/dc-scm-rot-jumper-card
93. *NXP-Robotics/MR-ESC-AM32 - GitHubHelp*. https://githubhelp.com/NXP-Robotics/MR-ESC-AM32
94. *GitHub - antmicro/fmc-sata-adapter: Adapter board exposing SATA M.2 SSD on FMC board-to-board connector*. https://github.com/antmicro/fmc-sata-adapter
95. *GitHub - antmicro/sdi-mipi-video-converter: SDI to MIPI CSI-2 video converter · GitHub*. https://github.com/antmicro/sdi-mipi-video-converter
96. *pico-ice/Board at main · tinyvision-ai-inc/pico-ice · GitHub*. https://github.com/tinyvision-ai-inc/pico-ice/tree/main/Board
97. *GitHub - NXP-Robotics/MR-NAVQ95: Proof of concept design files · GitHub*. https://github.com/NXP-Robotics/MR-NAVQ95
98. *GitHub - antmicro/sdi-mipi-bridge: Antmicro's open source 3G SDI into MIPI CSI-2 converter · GitHub*. https://github.com/antmicro/sdi-mipi-bridge
