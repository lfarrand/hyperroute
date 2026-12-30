# Round 5 hardware sources for v8 review

30 December 2026 · StudyPC · Track 1B · Codex

The [manifest](manifest.json) lists **27 new candidate owners, 6 holds and 5 exclusions**.
Each candidate has a routed KiCad board and matching schematic at a pinned commit.
The hardware grants are MIT for 25, Apache-2.0 for Melexis and CERN-OHL-P-2.0
for Nozomi Networks. All 38 rows have `training_approved: false` and
`release_approved: false`. This review grants no permission and selects no panel.

## First 15 for Lee to review

Priority reflects the variety of checks a board supports, especially repeated channels,
unit conversions, pad traversal and the distinction between simulation and measurement.
The figures count pad records and route segments in the named board file.
They do not certify connectivity, electrical performance or safety.

| Rank | Owner and design | Pads / segments | What to check |
|---:|---|---:|---|
| 1 | [yassinechouk — Analog 5 A buck converter](https://github.com/yassinechouk/buck-pi5/tree/8a51b8d31808726e6eee25258e0c8da2cfb3d496) | 331 / 398 | Trace the switch node, bootstrap and overcurrent comparator across sheets. Distinguish capacitance from ESR and ESL in the ngspice netlist. |
| 2 | [emilefarine — Atomic force microscope acquisition multiplexer](https://github.com/emilefarine/redpitaya-afm/tree/f8599b0227bdee579ca7aad63d21cff07d23bc70) | 705 / 1272 | Follow the ADG1409 selector through OPA828 buffers to the summing stage. Compare pF compensation and supply bypass values. |
| 3 | [alexWandugu — Four-channel quadcopter ESC](https://github.com/alexWandugu/4in1-ESC-STM32F407-DRV8323/tree/2f3f61a4e7630d2558f5de0f92ac90d4b7650756) | 819 / 1350 | Distinguish four DRV8323 gate drivers by channel and phase before following a current feedback path to the ADC. |
| 4 | [Eminkaya0 — 866.5 MHz energy-harvesting tag](https://github.com/Eminkaya0/passive-868mhz-backscatter-tag/tree/60d898e845559507118b88e0c086286113f9bcfc) | 70 / 101 | Follow the differential antenna through the matching network to the rectifier. Compare sub-pF values and transient time units in the v3 circuit. |
| 5 | [merouanelakdim — Four-channel precision DAQ](https://github.com/merouanelakdim/daq-high-precision-module/tree/a6ba059e9bb88d000c07ee4254f709369317900c) | 154 / 230 | Distinguish four filtered inputs from the ADS8681 reference and bypass nets. Test spaced units, including the micro sign. |
| 6 | [8aChristian — Multi-cell BMS and USB-C PD hub](https://github.com/8aChristian/-Smart-Multi-Cell-BMS-USB-C-Power-Delivery-Hub-2S-3S-45W-65W-/tree/201aa1557736132cca597f0e8fc7357195df90f8) | 256 / 619 | Relate the BQ25792 charger, shunts and charge gate to battery and SMBus nets. Parse voltage suffixes separately from capacitance. |
| 7 | [DerZaske — Motor-control ADC validation platform](https://github.com/DerZaske/adc_validation_platform/tree/1f5a3a86e8eb2b03702a93c287dc4015aac3f567) | 583 / 847 | Trace jumper selection across analog ground, signal conditioning and ADC inputs. Compare equivalent nF and µF notation. |
| 8 | [NozomiNetworks — SDR antenna selector](https://github.com/NozomiNetworks/NN-antenna-manager/tree/dadc157eec4c0b50b846958452eaf387028cd8dc) | 258 / 592 | Identify the active RF paths among coaxial ports, control lines and unpopulated capacitor positions. |
| 9 | [GyrocopterLLC — Flatmcu three-phase bridge](https://github.com/GyrocopterLLC/flatmcu/tree/3aaa0e0ca081db3d43597d0f6659527470e3d8d0) | 423 / 1149 | Distinguish Hall inputs from shunt current sensing around the DRV8353RS bridge and trace their controller connections. |
| 10 | [heinzmmo — Photoelectric sensor array](https://github.com/heinzmmo/light-barrier-array/tree/e8106058a758f0fa895bb4c3d44cc63679645749) | 135 / 211 | Separate repeated photodiode amplifier channels from the adder. Check compensation units against the LTspice topology. |
| 11 | [tsuyoshi-otake — Two-channel USB-C power monitor](https://github.com/tsuyoshi-otake/usb-power-hub/tree/c92c76cdce7637031ad63e768d00e6ab4d22410c) | 891 / 2782 | Follow high, medium and low current ranges through two channels to the ADC. Distinguish shunt values from filter capacitance. |
| 12 | [NgxLuis — Three-cell PD power bank](https://github.com/NgxLuis/30W-PD-Power-Bank/tree/a55601e19fff687b4632196aefc50fb1d8318e34) | 599 / 919 | Separate cell taps, CC lines and compensation nets. Parse shunt resistance and capacitor ratings with slash-separated voltages. |
| 13 | [plansf — 915 MHz LC band-pass filter](https://github.com/plansf/915-MHz-RF-Bandpass-Filter/tree/6562019b1725641a35f9fcba7acec949b34f6995) | 22 / 14 | Compare an ideal AC sweep with the routed matching network. Detect the absence of physical VNA measurements. |
| 14 | [melexis — MLX81339 motor-driver master](https://github.com/melexis/mcm-81339-pcb/tree/c71180b8017e244f630bad03e1673cbecad33f89) | 396 / 701 | Distinguish current monitoring, level shifting and motor-driver control. Identify missing component values without guessing. |
| 15 | [Coestaris — Voltage-controlled oscillator](https://github.com/Coestaris/hw-uvco/tree/c6a41157f3f65736878e0458ea00c909c19b5ab4) | 357 / 626 | Compare trigger and target edges across four period measurements in the revision 2 SPICE deck. Keep revision 1 routing separate. |

The other twelve give the reviewer choices for a 16–20 owner panel. For example,
[PicoballoonLabs](https://github.com/PicoballoonLabs/Debug-Boards/tree/6f9c851de9db8a2f773d274a2679c9e094a9de11) adds an open, short, load and thru fixture,
[shanebri](https://github.com/shanebri/ESP32-Supervisor-GNSS-HAT/tree/cf7fbf0fc5757f6890335a48e5349a2968c207b6) adds a GNSS receiver with a separate supervisor,
and [shyver](https://github.com/shyver/Precision-Light-Sensor-AFE/tree/b92f80e07ffa7434103cf6a282cdb734b2820569) has a small transimpedance amplifier with three
capacitor prefixes. Across the 27 designs there are eight RF boards, eight
instruments, four motor boards, four battery boards and three power converters
or monitors.

## What the review covers

- For Item 625, review only first-party circuit facts, pad connections, component
  values, placement and routing from the specified board and matching schematic.
  The hashes identify the source files. They do not clear every embedded asset.
  Keep notices and attribution. Strip library geometry, symbol graphics, fonts,
  logos, third-party footprints, models, firmware, binaries, generated production
  files, images and linked material. Apply each row’s narrower `conflict_check`.
  Omit any dependency whose scope cannot be established.
- Six candidates have a separately hashed circuit or simulation sheet. Review
  original wiring or analysis directives only. No model files or external
  libraries are included. No upstream program or simulation ran.
  The two [RF915 Touchstone outputs](https://github.com/plansf/915-MHz-RF-Bandpass-Filter/tree/6562019b1725641a35f9fcba7acec949b34f6995/results/simulation)
  are simulations. Its [measurement notes](https://github.com/plansf/915-MHz-RF-Bandpass-Filter/blob/6562019b1725641a35f9fcba7acec949b34f6995/measurements/README.md)
  explicitly report no physical acquisitions. The measured
  [VNA switch terms](https://github.com/ZiadHatab/vna-switch-terms/tree/c719d9fbf4c35873335adbd8927f7ad42188a25c) stay on hold because they lack a board
  pair and the data grant needs confirmation. No measured S-parameter set
  qualified with a candidate board.
- GitHub’s license detector can select a different grant from the one that
  governs hardware. [OpenBMS](https://github.com/open-batt/openbms-hardware/blob/e5d53a634091c8497ee1d669373ec1b5d39a1a0d/README.md) names both MIT and
  CERN-OHL-S. [ADC FMC](https://github.com/darshp848/adc-fmc-board/blob/ad494eebd85c68fd215e67eecab21d4714ef2e3c/LICENSE-HARDWARE) puts hardware under
  CERN-OHL-S despite permissive documentation and software.
  [Actonator](https://github.com/JeyRunner/actonator/blob/654cb4002455826c95d11f76e109b46b32e26781/motor_driver/hardware/motorDriver.kicad_pcb) embeds a reserved-rights footprint.
  The [OHWR precision ADC](https://ohwr.org/projects/opt-adc-10k-32b-1cha)
  and [FMC ADC](https://ohwr.org/projects/fmc-adc-250m-16b-4cha) list
  weakly reciprocal v2 and v1.1 respectively. Neither entered the manifest.
- Before Item 634 selection, reconcile concurrent Round 5 lists by owner and
  design family. Keep an entire reserved family out of training, validation,
  calibration, retrieval and tuning for Lite, Fast 4B, Pro 8B, 30B-A3B MoE
  and GNN. Keep this review and the query log out of model inputs. Choose
  questions privately after approval and retire the whole panel after use.

## How the overlap check works

At base `5e8b444d46e00b65d0ba8b0e43c88f3407a4b1b7`, the
[v7 manifest](../../../bench/sweeps/2026-12-30_ai-train-m5max-mlx-v7/corpus_manifest.json)
names 154 training and seven validation owners. It commits to the sealed roster
without listing the names. The [v7 notes](../../../bench/sweeps/2026-12-30_ai-train-m5max-mlx-v7/README.md)
place all 16 retired owners in Round 4. Keeping the first owner per permissive
URL (Codex then Neon) gives 74 labels for 79 URLs. Their union with the 161
named owners gives 177. Retaining both alternate labels gives 179. This check
covers the retired group by excluding the entire parent set. It does not
require opening the private roster.

1. Load all seven Round 1–4 manifests (515 rows, including holds and exclusions),
   v7 sources and exclusions, earlier source notes and query logs, and provenance
   under all eight benchmark directories. Compare case-folded owner names and
   repository roots, stripping tree, blob, revision, query and `.git` suffixes.
   Reject an owner match even for a different project.
2. Resolve 379 distinct prior GitHub repository references from manifest sources
   and benchmark metadata through the repository API. Four names redirected or
   changed. Compare numeric owner and repository IDs too. All 38 reviewed
   repositories have distinct owners, are non-forks and have zero matches.
3. Compare SHA-256 for all 71 KiCad boards in the 38 reviewed repositories
   (47 files across the candidates) with previous recorded hashes and all
   140 benchmark board files (139 distinct hashes). Zero matches. Byte hashes
   cannot detect every redrawn board or an author with unrelated accounts.

The [query log](raw_queries.json) records eight Parallel CLI advanced searches,
one research run, one eight-page extraction and GitHub search ranks. Eight
GitHub search requests hit the rate limit. No failed query supplied evidence.
For each retained repository, compare the GitHub license API response with
the pinned file bytes, read the root grant and README, inspect nested notices,
and scan board, sheet, project and documentation text for conflicting terms.
For candidates, check the pinned board and sheet hashes again and inspect
component values and named nets. This was a static review. No KiCad DRC,
model evaluation or training was performed. Only research notes and metadata
are recorded here.
