# Permissive Hardware ECOs and Review Corpora

## Executive Summary

- **The 30-candidate target is not met.** The evidence supports **two repositories for documentary ECO cases**, plus review-rule resources; it does not establish 30 distinct, non-excluded repositories with licensed native hardware, licensed errata, and real defect-to-fix histories. Do not treat a rule tool or a single-release board as another ECO corpus. [1] [4]
- **Easyduino has two strong real-world cases.** Its README says the RP2040 v1.0 flash pinout prevented boot and v1.1 worked; its ESP32-S3 history records missing control resistors and crossed serial signals. The project declares CERN-OHL-P-2.0 for the project. [1] [1]
- **TinyTapeout’s TT01–03 demo board records a bring-up fix.** Its changelog says reset rose with the supply and caused glitches; a capacitor in version 2.2.4 improved boot in tests. PCB and documentation are declared Apache-2.0 and CC0 respectively. The documentation license link in that README needs repair or separate confirmation before release. [4] [5]
- **Matched CAD revisions are the remaining bottleneck.** Both repositories have native KiCad board and schematic files, but the specific old and corrected native files have not been independently mapped to immutable revisions here. The text cases are useful now; do not label them verified CAD-diff pairs yet. [5] [2] [3]
- **OpenServoCore is a high-value conditional lead, not an unconditional approval.** Its in-repository changelog records built Rev A and validated Rev B, including reversed battery polarity and a UART conflict. The hardware license is permissive, but its stated scope names board files without explicitly naming the changelog; obtain clarification for that document. [6] [8]
- **Structured rules can supplement, not replace, ECO evidence.** TraderGau supplies MIT-licensed fab rules and paired test boards; `better_erc` supplies rule IDs, explanations and test schematics. These are principally engineered checks or fixtures, not evidence of field-discovered failures. [20] [21]
- **License at file level.** Exclude unlicensed issue/PR comments and third-party material whose rights have not been established. CERN-OHL-S, CC-BY-SA and MPL-2.0 fail the specified filter even when a repository is otherwise useful. [14] [16] [17]

## Real-world ECO cases: documentary approval, CAD pairing pending

**Takeaway:** The following two repositories meet the substantive documentary test for real bring-up problems and contain native KiCad designs. They are the best candidates for *text-level* preference examples. A production dataset requiring both native CAD states must first resolve the version-specific files and any third-party component licenses.

### 1. Easyduino — two board histories in one repository

- **Repository and documentation:** Hanqaqa/Easyduino; in-repo README and bring-up history.
- **License:** CERN-OHL-P-2.0, `License.txt`. The README applies the license to “this project,” not just firmware; its account of the defects is in that repository. Independently review any bundled vendor datasheets or non-standard libraries before including them. [1] [1]
- **Native files:** RP2040 board directory: `Easyduino_RP2040.kicad_pcb`, `Easyduino_RP2040.kicad_sch`. ESP32-S3 directory: `Easyduino_ESP32S3.kicad_pcb`, `Easyduino_ESP32S3.kicad_sch`. These paths identify current files, not independently verified v1.0 and v1.1 snapshots. [3] [2]
- **RP2040 v1.0 → v1.1:** Flash pins were mixed up and the board could not boot; the author reports v1.1 working. This supports a preference for checking the flash-device pin mapping and boot path over assuming a software fault. It does not, by itself, identify the exact net-level patch. [1]
- **ESP32-S3 v1.0 → later revision:** The account identifies missing pull-up/pull-down arrangements on the CP2102 reset/suspend signals and crossed TX/RX; it calls for a v1.2 correction and later says the board works. Preserve the sequence and avoid asserting which exact fix was independently verified on which physical spin. [1]

**DPO value:** High for pinout, boot, and serial-interface reasoning; use the README as a diagnosis and request a schematic-backed answer only after mapping historical files. The author says the boards were manufactured and tested, but no separate bench measurements are provided for these individual fixes. [1]

### 2. TinyTapeout TT01–03 demo board — reset and interface revisions

- **Repository:** TinyTapeout/tt123-demo-pcb.
- **Licenses:** PCB: Apache-2.0 `LICENSE`. Documentation: the README license statement says CC0-1.0. Its linked `CC0_license` file was unavailable when checked; the explicit grant is useful evidence, but repair or obtain confirmation of the exact documentation scope before commercial dataset release. [5]
- **Files:** `mpw-mb1.kicad_pcb`, `mpw-mb1.kicad_sch`, and in-repo `CHANGELOG.md`. [5]
- **Version 2.2.4:** Bring-up exposed a Caravel reset pull-up that rose with the supply and glitched operation. The changelog says testing indicated that delaying the transition with a capacitor gave decent boot. This is a reported test result, not proof of complete power-sequencing qualification. [4]
- **Version 2.2.0:** The changelog also records reworked button debounce, reset/clock mapping and a DIP-switch orientation change. These are useful review targets, but the entry alone does not establish separate measured failure and validation for every change. [4]

**DPO value:** High for reset timing, component selection and avoiding unsupported confidence; a strong chosen response would trace reset behavior through startup and propose an evidence-backed RC change. The exact pre-fix and post-fix CAD commits and their file-level licensing remain to be pinned before treating the pair as a fully verified native-design diff. [4] [5]

## Conditional hardware leads and explicit exclusions

**Takeaway:** Good engineering evidence is not enough when the requested rights or matched correction are unresolved.

| Repository | Evidence and paths | Decision |
|---|---|---|
| OpenServoCore/open-servo-core | `hardware/boards/osc-dev-v006/CHANGELOG.md` says Rev A was built and Rev B validated; Rev B fixes reversed battery polarity, rail labels and a half-duplex UART buffer conflict. The board directory contains `.kicad_pcb` and `.kicad_sch` files; the changelog identifies historical tag `osc-dev-v006-rev-a`. | **Hold for documentation-license clarification.** Hardware license: CERN-OHL-P-2.0, but the root notice explicitly enumerates schematics, layouts and board files, not the changelog. Verify its license and both revision-specific CAD paths. Current Rev 3A is explicitly unvalidated; do not extrapolate Rev B validation to it. [6] [8] [7] |
| TinyTapeout/tt-demo-pcb | TT06 native files; historic revision index. The breakout README reports production demo boards with low-value resistors that required removal or replacement, and crossed `reset_n`/`increment` on the TT07 breakout. | **Hold as an ECO pair.** The TT06 README states Apache-2.0 for the PCB and CC0 for documentation, but the evidence reviewed does not establish a corresponding later corrected native-design snapshot for these specific faults. Do not confuse a breakout defect with a demo-board defect. [12] [10] [10] |

### License and scope quarantine

| Repository | Reason for exclusion under the requested filter |
|---|---|
| oxidecomputer/hw-spimux | MPL-2.0, excluded despite in-repo Model Change Notices and KiCad files. [17] [17] |
| keeos-io/ogham | Hardware **and** documentation are CC-BY-SA-4.0; firmware being MIT does not cure the hardware restriction. [14] |
| stoatworks-labs/canary | Board CERN-OHL-S-2.0; documentation CC-BY-SA-4.0. [16] |
| Allegra42/ZEReader-KiCad | Project declares CERN-OHL-S-2.0. [15] |
| Open-BeatBox | Documentation is CC-BY-4.0, but its hardware repository is CERN-OHL-S-2.0. A permissive manual does not make the board files eligible. [18] |
| MadsRudolph/vinyl-adc | **Rights unresolved:** README says “MIT License” but describes personal and educational use; the actual file-level commercial grant and standalone license were not verified. This is a clarification hold, not a finding that MIT prohibits commerce. [19] |

The user’s previously cataloged owners and repositories are excluded regardless of license quality. GitHub issue and PR comments are not admitted as training text merely because the repository itself has a permissive license.

## Permissive review-rule resources

**Takeaway:** These are separate engineering-review and synthetic-test resources, not additional real-world ECO repositories. The license listed applies to the repository’s own material as stated; assess imported examples, dependencies, standards and vendor documents separately.

| Resource and exact license | Source material and review value | Limitation |
|---|---|---|
| TraderGau/kicad-customdesignrules, MIT | `JLCPCB/` and `PCBWay/` pair `.kicad_dru` rules with test boards and schematics intended to exercise pass/fail behavior. Good for DFM and test-driven preferences. | Tests are designed fixtures, not documented field ECOs. Validate fab capabilities and rule behavior on the target KiCad version. [20] |
| rmskkn/better_erc, MIT **or** Apache-2.0 | Rule IDs, explanations and test schematics cover I²C pull-ups, USB-C CC resistors, rail sources and capacitor ratings. | Useful for schematic-review examples; test cases are not automatically real board failures. [21] |
| fxp/ee-skills, MIT | `catalog/` contains a reported **531** sourced rules across high-speed SI, EMC/ESD, power, thermal and DFM. | Rule text is Chinese; the authors document source disagreements and limitations. Verify thresholds against the actual primary source; third-party sources are not relicensed by the repository. [22] [22] [22] |
| aklofas/kicad-happy, MIT | EMC rule reference gives named rules, thresholds, rationales and possible fixes for reference-plane gaps and decoupling. | Treat thresholds as review prompts, not universally valid design limits; do not assume externally sourced test boards inherit the tool’s MIT license. [29] [23] |
| ltwmori/designGuardDesktopApp, MIT | Checks include decoupling, trace current capacity, plane gaps, crosstalk and return vias. | Tool output requires engineering validation; the rule set is not a measured ECO history. [24] [24] |
| Open-Power-Electronics/OpenPE, Apache-2.0 | In-repo `docs/DESIGN-RULES.md` describes schematic ERC, layout DRC, assembly checks and rule IDs. | The project says the checks are not hardware or manufacturing qualification; third-party assets retain their own licenses. [27] [26] |
| ramalamadingdong/gerber-check, MIT | `tests/make_test_package.py` plants fab-output defects including thin power traces, keepout copper and silkscreen outside the board. | Synthetic Gerber fixtures; the authors say passing does not prove the board works. [25] [25] |
| sabas0ba/kicad_skills, Apache-2.0 | In-repo review guides and commands for schematic and PCB review, checks and fabrication reporting. | Review workflow/tool, not a verified physical ECO dataset. Container and external inputs have separate licensing. [28] [28] |

## Synthesis

**Recommended order:** First, build a small text-level pilot from Easyduino’s RP2040 and ESP32-S3 histories and TinyTapeout’s reset entry. Second, obtain explicit changelog licensing for OpenServoCore, then pin historical board and schematic blobs for each before/after case. Third, add carefully labeled rule and synthetic examples from the table to improve coverage, especially EMC and DFM. Do not count those synthetic examples toward the requested real-world ECO total. [1] [4] [6]

For each training record retain: repository and commit, exact file paths, applicable license and notice, prior design state, observed symptom, root cause, change, validation evidence and its limits. Separate **documented observation**, **author-reported inference**, and **reviewer hypothesis**. Split training and evaluation by board family and revision history to reduce leakage; do not manufacture rejected answers by asserting unsupported diagnoses as fact.

The principal trade-off is **quantity versus provenance**: the present evidence is useful for pinout, reset and power/ground reasoning, but does not substantiate 30 approved candidates or a broad set of measured SI, EMC and thermal ECOs. CC-BY and Apache require applicable attribution/notice handling, and permissible model-weight distribution is not a substitute for checking third-party rights, contractual terms or jurisdiction-specific legal questions. Have counsel approve the final dataset and release process. [22] [26]

## References

1. *GitHub - Hanqaqa/Easyduino: Easily dive into different PCB KiCad designs of the most popular microcontroller devboards · GitHub*. https://github.com/Hanqaqa/Easyduino
2. *Easyduino/ESP32S3 at master · Hanqaqa/Easyduino · GitHub*. https://github.com/Hanqaqa/Easyduino/tree/master/ESP32S3
3. *Easyduino/Raspberry Pi Pico 2040 at master · Hanqaqa/Easyduino · GitHub*. https://github.com/Hanqaqa/Easyduino/tree/master/Raspberry%20Pi%20Pico%202040
4. *tt123-demo-pcb/CHANGELOG.md at main · TinyTapeout/tt123-demo-pcb · GitHub*. https://github.com/TinyTapeout/tt123-demo-pcb/blob/main/CHANGELOG.md
5. *GitHub - TinyTapeout/tt123-demo-pcb: Tiny Tapeout Demo board for TT01, 02 & 03 · GitHub*. https://github.com/TinyTapeout/tt123-demo-pcb
6. *open-servo-core/hardware/boards/osc-dev-v006/CHANGELOG.md at main · OpenServoCore/open-servo-core · GitHub*. https://github.com/OpenServoCore/open-servo-core/blob/main/hardware/boards/osc-dev-v006/CHANGELOG.md
7. *open-servo-core/hardware/boards/osc-dev-v006 at main · OpenServoCore/open-servo-core · GitHub*. https://github.com/OpenServoCore/open-servo-core/tree/main/hardware/boards/osc-dev-v006
8. *GitHub - OpenServoCore/open-servo-core: The goal of this project is to create an open servo controller board and firmware. · GitHub*. https://github.com/OpenServoCore/open-servo-core
9. *open-servo-core/LICENSE-HARDWARE at main · OpenServoCore/open-servo-core · GitHub*. https://github.com/OpenServoCore/open-servo-core/blob/main/LICENSE-HARDWARE
10. *GitHub - TinyTapeout/breakout-pcb: Tiny Tapeout breakout PCBs · GitHub*. https://github.com/TinyTapeout/breakout-pcb
11. *GitHub - TinyTapeout/tt-demo-pcb at tt06 · GitHub*. https://github.com/TinyTapeout/tt-demo-pcb/tree/tt06
12. *tt-demo-pcb/README.md at tt06 · TinyTapeout/tt-demo-pcb · GitHub*. https://github.com/TinyTapeout/tt-demo-pcb/blob/tt06/README.md
13. *tt-demo-pcb/doc/historic/README.md at main · TinyTapeout/tt-demo-pcb · GitHub*. https://github.com/TinyTapeout/tt-demo-pcb/blob/main/doc/historic/README.md
14. *GitHub - keeos-io/ogham: Ogham — a dual-voice bytebeat synthesizer for Eurorack. Firmware (MIT) and hardware (CC BY-SA 4.0). · GitHub*. https://github.com/keeos-io/ogham
15. *GitHub - Allegra42/ZEReader-KiCad: ZEReader is an open source hardware and software E-Book Reader platform. Originally developed as a bachelor's thesis in electrical engineering, the project now evolves as a hobby initiative dedicated to further develop this hackable and customizable platform. · GitHub*. https://github.com/Allegra42/ZEReader-KiCad
16. *GitHub - stoatworks-labs/canary: Open-hardware IP-to-CAN converter compatible with the d&b R70 Ethernet-to-CAN protocol. ESP32-S3, W5500, isolated CAN, 3D-printed case. Not affiliated with d&b audiotechnik. · GitHub*. https://github.com/stoatworks-labs/canary
17. *GitHub - oxidecomputer/hw-spimux: PMOD Quad SPI flash mux debug board · GitHub*. https://github.com/oxidecomputer/hw-spimux
18. *GitHub - Open-BeatBox/Open-BeatBox_Documentation: Open-BEATBox technical manual, assembly tutorials and Master BOM · GitHub*. https://github.com/Open-BeatBox/Open-BeatBox_Documentation
19. *GitHub - MadsRudolph/vinyl-adc: Discrete 3rd-order delta-sigma stereo audio ADC, built from op-amps and logic gates: a four-layer Raspberry Pi HAT made by PCBWay, with KiCad files, SPICE simulations and measurements · GitHub*. https://github.com/MadsRudolph/vinyl-adc
20. *GitHub - TraderGau/kicad-customdesignrules: KiCad 8 custom design rules matching JLCPCB and PCBWay manufacturing capabilities · GitHub*. https://github.com/TraderGau/kicad-customdesignrules
21. *GitHub - rmskkn/better_erc: Design checks for electronics, from digital to RF: knows what an I2C bus, a pull-up or a power rail is. Reads KiCad, Altium and OrCAD. · GitHub*. https://github.com/rmskkn/better_erc
22. *GitHub - fxp/ee-skills: Electronics-design skills for Claude Code: 531 sourced best-practice rules (RF, power, low-power, audio, analog, high-speed, EMC/ESD, HV, thermal, DFM) + KiCad verification harness · GitHub*. https://github.com/fxp/ee-skills
23. *aklofas/kicad-happy/skills/emc/references/pcb-emc-rules.md*. https://github.com/aklofas/kicad-happy/blob/main/skills/emc/references/pcb-emc-rules.md
24. *GitHub - ltwmori/designGuardDesktopApp: Pre-flight checks for KiCAD PCB designs · GitHub*. https://github.com/ltwmori/designGuardDesktopApp
25. *GitHub - ramalamadingdong/gerber-check: Checks a KiCad fab package against what you meant to build - reads the gerbers, not the project. One file, no dependencies. · GitHub*. https://github.com/ramalamadingdong/gerber-check
26. *GitHub - Open-Power-Electronics/OpenPE: AI-Native Workbench for Power Electronics Engineers · GitHub*. https://github.com/Open-Power-Electronics/OpenPE
27. *OpenPE/docs/DESIGN-RULES.md at main · Open-Power-Electronics/OpenPE · GitHub*. https://github.com/Open-Power-Electronics/OpenPE/blob/main/docs/DESIGN-RULES.md
28. *GitHub - sabas0ba/kicad_skills: Container-based toolkit for circuit design: datasheets, SPICE simulation and KiCad review · GitHub*. https://github.com/sabas0ba/kicad_skills
29. *GitHub - aklofas/kicad-happy: KiCad design review for AI agents: schematics, PCB layouts, Gerbers, EMC, SPICE, parts sourcing and fab prep. · GitHub*. https://github.com/aklofas/kicad-happy
