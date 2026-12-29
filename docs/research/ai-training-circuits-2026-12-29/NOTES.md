# Circuit sources and local model packs

**29 December 2026.** We checked [Phase BX](../../PLAN.md#620-supervise-one-offline-ai-worker-per-project)
at `2aabd609fec1310cdcc5c96ef9829025c93110ea`. This study covers items 620 to 634.

Start with Glasgow rev C3, the Antmicro USB-C adapter and the KiCad Simulation Examples.
Use the two ngspice RC decks as one control. The NXP motor controller is the first manufacturer board to check.
Use a separate model pack. Keep private corrections on the owner's machine.

## Research record

Both Parallel CLI runs used processor `ultra` and text output.
Only the line ends changed to LF. These SHA-256 values identify the reports.

- [Prompt 1](PROMPT-01.txt) and [report 1](REPORT-01.md) cover manufacturers, hardware and circuit synthesis.
  Run `trun_a9856c037042402891f297754a6bd968`.
  SHA-256 `dab2da3a53c193ca868e9821be13099d9197c393d4ed3fb9752fa766076c20b2`.

- [Prompt 2](PROMPT-02.txt) and [report 2](REPORT-02.md) cover datasets, devices and model packs.
  Run `trun_a9856c03704240289deda140a29e8330`.
  SHA-256 `1e57340cdc350b622f2a42488cf7040837e68a5452c4042c0b4657be3813fb61`.

We read the primary sources on 29 December 2026. We checked repository trees, license texts, selected design files and model cards.
We did not run third-party code, train a model, download model weights or simulate the examples.
The reports give leads. The checks below take precedence. No source here has release approval.

## How to read the manifest

The [JSON array](training_sources_manifest.json) lists 83 source records and exclusions.
Each row gives a source URL, evidence URL, scope, revision where available and verification method.
Use the full revision in the row. A URL without a revision requires a snapshot before use.

The rank starts at 1 within each tier. Zero excludes the row from the queue for model updates.
A nonzero rank orders the checks. It does not authorize an import.

- `redistributable_weights: true` means the identified grant supports a commercial candidate, subject to the checks below.

- `false` excludes this use under our release policy. Some of these licenses permit commercial use with other conditions.

- `null` means the rights or scope remain uncertain. Stop the import.

- Require a separate signed file list and the item 625 permissions. Every `training_approved` value here is false.
  Reject an absent field, unknown value or revision mismatch. Never import an entire repository from a row.

- Tier A identifies real designs and component sources. Tier B identifies datasets and benchmarks.
  Tier C below specifies new work. No generator artifact exists to import.
  The model and reference rows can never supply circuit examples.

## License and redistribution matrix

A training run can copy files. An archive can redistribute those files.
A weight file can contain recoverable material. Check these acts separately.
No general rule makes all trained weights derivative works or exempts them.
Use the same review for a low-rank adapter, a quantized copy and a merged checkpoint.

| Grant on the actual input | Copies for commercial training and supply of the source | Decision for open commercial weights |
|---|---|---|
| CC0-1.0 or 0BSD | Use the covered work. Record its origin and third-party exceptions. | Candidate. Check patents, marks and other rights separately. |
| MIT or BSD-3-Clause | Retain copyright, terms and disclaimer as applicable. BSD also covers binary documentation and forbids endorsement. | Candidate. Supply notices with the pack and preserve upstream credits. |
| [Apache-2.0](https://www.apache.org/licenses/LICENSE-2.0), section 4 | Include the license, preserve applicable notices, identify changed files and carry relevant NOTICE text. | Candidate. Record modifications and parent digests. Check the patent grant and termination terms. |
| [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/legalcode.en) | Credit creators, retain notices, link the source and license, and indicate changes. Check database rights. | Candidate. Supply durable attribution. Do not restrict the licensed material. |
| [CERN-OHL-P-2.0](https://opensource.org/license/CERN-OHL-P-2.0), sections 3 and 4 | Keep notices. Date and describe changes. Supply the license and give product recipients access to notices. | Candidate after a check of the covered source and any product obligations. |
| [CERN-OHL-W-2.0](https://opensource.org/license/CERN-OHL-W-2.0), S v2 or v1.2 | Check source availability and reciprocal conditions for the specific version. W limits reciprocity. S has wider scope. | Hold for separate review of what the recipient receives. W is reciprocal. |
| GPL or [CC BY-SA](https://creativecommons.org/licenses/by-sa/4.0/legalcode.en) | Commercial use is possible. Check corresponding source for covered GPL works and share-alike terms for shared adaptations. | Exclude from the first pack. Use of a separate simulator alone does not establish a license on its output. |
| Noncommercial, no grant, reserved rights or device-only terms | Obtain explicit authority for the proposed copies, training, derivatives and distribution. | Exclude. An adapter, a summary or an altered net name cannot cure an unauthorized copy. |

[US section 102(b)](https://www.law.cornell.edu/uscode/text/17/102) distinguishes methods and principles from their expression.
[Section 107](https://www.law.cornell.edu/uscode/text/17/107) requires a case-specific review.
[UK section 29A](https://www.legislation.gov.uk/ukpga/1988/48/section/29A) concerns lawful access for noncommercial research and limits transfer.

[EU Directive 2019/790](https://eur-lex.europa.eu/legal-content/EN/TXT/?uri=CELEX:32019L0790), articles 3 and 4, distinguishes research institutions from general text and data mining.
Check lawful access, rights reservations, local implementation, retention and database extraction.

None of these provisions gives a general right to publish the input.
Check contracts, confidentiality, patents, design rights and trademarks separately.
Obtain legal review before release. A clean room reduces risk. It cannot guarantee rights in all jurisdictions.

## Manufacturer documents

Keep these documents outside prompts, indexes, model inputs and distributed packs.
Check the document notice, download terms and repository grant for each artifact.
An all-rights-reserved line can coexist with a narrow grant. Silence about AI gives no additional permission.

| Manufacturer and primary terms | Boundary of the checked grant |
|---|---|
| [Infineon](https://www.infineon.com/legal/usage-terms) | Unmodified information for noncommercial or personal use with notices and source credit. The [Lite SBC shield](https://github.com/Infineon/SBC-for-Arduino) has Gerbers and PDFs. Its MIT software text does not clearly cover them. The [motor library](https://github.com/Infineon/DC-Motor-Control-BTN8982TA) has MIT code and no PCB. |
| [STMicroelectronics](https://www.st.com/content/st_com/en/about/terms-of-use.html) | Personal site use. The [open platform agreement](https://www.st.com/resource/en/license_agreement/open_platform_license_agreement.pdf) ties reference material to evaluation, tests and development of ST application boards. It limits further distribution. |
| [Analog Devices](https://www.analog.com/en/who-we-are/legal-and-risk-oversight.html) | Internal information use. The [design notice](https://www.analog.com/en/resources/reference-designs/reference-design-disclaimer.html) expressly includes datasheets, kits and reference designs for applications with ADI products. Separate grants appear below. |
| [Texas Instruments](https://www.ti.com/legal/terms-conditions/terms-of-use.html) | Personal or noncommercial unmodified copies with notices. The [resource notice](https://www.ti.com/en-us/legal/important-notice-and-disclaimer) limits use to applications with the specified TI products. |
| [NXP](https://www.nxp.com/pages/terms-of-use:TERMSOFUSE) | Personal noncommercial copies without changes. Additional MCP terms explicitly prohibit AI training on information from that service. Check the two separate hardware grants below. |
| [Microchip](https://www.microchip.com/en-us/about/legal-information/website-terms-and-conditions) | The site grant excludes derivative use and data mining. The [reference agreement](https://www.microchip.com/en-us/about/license-agreement-reference-design) restricts devices, copies, disclosure and sublicenses. |
| [Renesas](https://www.renesas.com/en/legal-notices) | Personal use. Obtain explicit consent for more extensive use, modification or transfer. |
| [onsemi](https://www.onsemi.com/terms-of-use) | One personal noncommercial copy or the customer order exception. Neither covers this corpus. |
| [Monolithic Power Systems](https://www.monolithicpower.com/en/legal-notice) | Personal noncommercial information with notices. No modification or onward transmission under this grant. |
| [Würth Elektronik UG003](https://www.we-online.com/files/pdf1/ug003b_user-manual-_we-altium-database-library_20230404.pdf) | The notice requires written permission for copies and restricts disclosure. This finding applies to that document. Check every other note separately. |

### Manufacturer exceptions

1. [NXP MR-ESC-MCXA-AM32](https://github.com/NXP-Robotics/MR-ESC-MCXA-AM32/blob/f58936e02cddcc2485b7081c1b3d49c61cb4df64/LICENSE)
   has one PCB and one schematic. NXP specifies `Apache-2.0 WITH SHL-2.1`.
   [Solderpad 2.1](https://solderpad.org/licenses/SHL-2.1/) permits the Apache-2.0 option. Record that choice. Exclude AM32 firmware.

2. [NXP Robotics MR-MCXN-T1-Hub](https://github.com/NXP-Robotics/mr_mcxn_t1_hub/tree/e562ae9ee66d4e4c1fbf8e9a2d382a0d9f1aa66d/kicad)
   has one PCB and nine sheets. Its workflow identifies the [CogniPilot source](https://github.com/CogniPilot/spinali_mcxn_t1_hub/blob/main/LICENSE).
   Both roots specify Apache-2.0. We checked all ten design headers. Count the mirror and original once.

3. [ADI education tools](https://github.com/analogdevicesinc/education_tools/blob/f3c45b78712a8ebfd1c46da9f066ea0b70d53760/LICENSE)
   assigns CC BY 4.0 to Fritzing files. We counted 303. Start with the six basic op amp examples.

   The same file assigns CC BY-SA 4.0 to PCB designs and restricts LTspice files to customers with ADI parts.
   [ADALM1000](https://github.com/analogdevicesinc/m1k-cad/blob/master/LICENSE) has CC BY-SA 3.0.
   The [ADICUP360](https://github.com/analogdevicesinc/EVAL-ADICUP360) BSD software text did not establish a KiCad board grant.

We found no other manufacturer design with a sufficiently clear permissive grant in this review.
This search cannot establish that none exists.

## Starter training corpus manifest

### Tier A. Real designs and decks

These are ranks for file review. Counts below are file counts at the manifest revisions.
We inspected representative files and their notices. No count measures unique circuits, build quality or electrical validity.

| Rank | Source and grant | First use and limit |
|---|---|---|
| 1 | [Glasgow rev C3](https://github.com/GlasgowEmbedded/glasgow/blob/main/docs/manual/src/license.rst), 0BSD or Apache-2.0 | Choose Apache. One PCB and three sheets cover FPGA I/O and level translation. Keep all revisions together. |
| 2 | [Antmicro USB-C](https://github.com/antmicro/usb-c-power-adapter), Apache-2.0 | One PCB and three sheets for PD and converters. The PCB and converter sheet contain Apache properties. |
| 3 | [KiCad Simulation Examples](https://github.com/feastorg/KiCad-Simulation-Examples#credits-and-license), CC0-1.0 | 58 KiCad sheets. Start with passive examples and the open-loop buck. The README explicitly excludes third-party SPICE models. |
| 4 | [ngspice](https://github.com/ngspice/ngspice/blob/69fd6d4793d81182fc66ae090076c4e0d07fed84/COPYING), BSD-3-Clause | The grant includes examples with exceptions. We read [RC measurements](https://github.com/ngspice/ngspice/blob/69fd6d4793d81182fc66ae090076c4e0d07fed84/examples/measure/rc-meas-ac.sp) and its control variant. Treat them as one band-pass network. Replace control commands with a trusted harness. |
| 5 to 8 | NXP ESC, [Antmicro SO-DIMM](https://github.com/antmicro/sodimm-ddr5-tester), [URTI](https://github.com/greatscottgadgets/urti-mainboard), NXP hub | Add a motor stage, a Kintex-7 DDR5 tester (17 sheets, Apache-2.0), RF instrumentation (18 sheets, CERN-OHL-P-2.0) and Ethernet. Check BGA escape and return paths separately. |
| 9 to 11 | [Olimex rev D](https://github.com/OLIMEX/ESP32-DevKit-LiPo), [HackRF One](https://github.com/greatscottgadgets/hackrf/blob/master/hardware/hackrf-one/LICENSE), [Antmicro PoE](https://github.com/antmicro/poe-usb-c-pd-converter) | Apache hardware for ESP32 and PoE. Exclude the Olimex GPL software and CC BY-SA manual. HackRF One has four sheets. Both Great Scott Gadgets PCBs identify CERN-OHL-P v2. |
| 12 to 15 | [Jetson Nano](https://github.com/antmicro/jetson-nano-baseboard), [two-channel motor board](https://github.com/shurik179/personal-robotics-motor-controller), ADI Fritzing, [DDR5 module](https://github.com/antmicro/ddr5-testbed) | Three Apache projects plus ADI CC BY. Check external libraries. Separate a brushed motor from an electronic speed controller. |
| 16 to 19 | [KiCad demo tree](https://github.com/KiCad/kicad-source-mirror/tree/169a01f45ec9833c5d0f63f37a3ca4abc3443f35/demos) and [SparkFun](https://github.com/sparkfun/SparkFun-KiCad-Libraries) | Jetson AGX Thor and Tiny Tapeout use Apache-2.0. RoyalBlue54L Feather uses CERN-OHL-P-2.0. SparkFun specifies CC BY 4.0 for components. Exclude all test families. |

[OHWR](https://ohwr.org/licences/) and [OSHWA](https://certification.oshwa.org/process/hardware.html) help find projects.
Check the design grant even for a certified board such as BeagleBone Black.
The [KiCad library exception](https://www.kicad.org/libraries/license/) distinguishes designs from library collections.
Do not export a symbol collection under that exception.

**File checks that changed the selection**

- BeagleConnect Freedom has a [CC BY 4.0 root](https://github.com/beagleboard/beagleconnect-freedom/blob/3f99c08de7d81991f95eb2c23f30798a129ffdcf/LICENSE).
  Its [C7 board](https://github.com/beagleboard/beagleconnect-freedom/blob/3f99c08de7d81991f95eb2c23f30798a129ffdcf/hw/KICAD/BeagleConnect%20Freedom%20C7.kicad_pcb)
  contains reserved-rights notices from Accelerated Designs. Resolve footprint rights first.

- [Sensything](https://github.com/Protocentral/protocentral_sensything_hardware) names CERN-OHL-P in the README and MIT in LICENSE.
  Resolve this difference before import. [ULX3S](https://github.com/emard/ulx3s/blob/master/LICENSE.md) requires three fixed logos.
  [PCSmithy](https://github.com/PCSmithy/pcs_bldc/blob/4f21d560304adb48df26b181cc4c8cdc4ea43885/LICENSES.md) assigns CERN-OHL-W v2 to hardware.

- Exclude SatNOGS rotator controller (CERN OHL 1.2), MNT Reform boards (CERN-OHL-S v2)
  and Adafruit DS3231 (CC BY-SA 3.0 with a text retention notice). The manifest links the terms.

  KiCad CM5 Minima uses S v2. OpenAir Max uses CC BY-SA 4.0.
  StickHub adds an exemption to CC BY-NC-SA 4.0. We did not assume that it covers weights.

### Tier B. Academic data and benchmarks

Use the manifest for the pinned tree or card behind each count. The publisher supplied counts unless we specify a tree count.
A dataset label applies only to rights that the publisher controls.

| Rank or hold | Direct check | Disposition |
|---|---|---|
| B1 | [SpiceBench](https://github.com/yogvidwankhede/spicebench/blob/d3d2f6c304c7947a77621aa1f5865afdaf18aaca/README.md) explicitly includes tasks in Apache-2.0. The [data card](https://github.com/yogvidwankhede/spicebench/blob/d3d2f6c304c7947a77621aa1f5865afdaf18aaca/DATASET.md) lists 30 development, 100 test and 400 confirmation requests in JSONL. | This resolves report 2's license question. Generate new targets. Reserve the original sets and exclude model answers. The 100 test tasks contain only 66 distinct requests. |
| B2 | [OpenYield](https://github.com/Weize-Lin/OpenYield) has Apache-2.0. It generates 6T and 10T SRAM. We counted six model files with the .spice suffix. | Six files do not mean six designs. The typical corner names a modified PTM model. Check model and OpenRAM rights or use independent devices. |
| B3 | [BeGAN](https://github.com/UMN-EDA/BeGAN-benchmarks) has BSD-3-Clause. We counted 4,000 generated and 26 real compressed SPICE files plus CSV maps. | The generated sets contain 1,000 ASAP7, 2,000 Nangate45 and 1,000 Sky130HD decks. Group variants by current map. Check technology inputs. IC power grids cannot validate PCB routing. |
| B4 | [NetlistBench](https://github.com/WoshiMayou/NetlistBench/blob/main/DATA_LICENSE.md) has 2,342 cases in 24 families. CC BY 4.0 covers cases and prompts. Apache covers scripts. | Keep public tasks for evaluation. The notice excludes the original ALIGN and AnalogGenie corpora. |
| B5 | [ADI2005 V3](https://huggingface.co/datasets/ADI2005/spice-circuits-finetune-v3) gives Apache-2.0 for 12,471 instruction pairs in 27 families. [V2](https://huggingface.co/datasets/ADI2005/spice-circuits-finetune-v2) labels 7,410 pairs MIT. | V3 reports a simulation sample of 500. Check all accepted rows and generator rights. V2 mixes 4,500 synthetic pairs with other sources, including Symbench. Hold V2. |
| B6 | [SKY130](https://huggingface.co/datasets/pphilip/analog-circuits-sky130/blob/main/NOTICE) has Apache-2.0 Parquet data with SPICE and metrics. The card reports 130,409 rows in 49 families, including 2,183 failures. | Preserve the three notices. Separate MIT OCB and BSD-3-Clause AnalogGym from AnalogToBi. The last notice reconstructs an absent MIT file. Check textbook rights. |
| Evaluation | [SGAnalog](https://github.com/Li-Yueting/SGAnalog) expressly includes data under Apache-2.0. Its README reports 933 circuits and 273 topologies from 125 repositories. We counted 1,448 .spice files. | [Attribution](https://github.com/Li-Yueting/SGAnalog/blob/88e9cdb2a29ee5dd31cc791bfe772573c1d2af4d/ATTRIBUTION.md) lists 144 repositories. We checked [one upstream license](https://github.com/0w5/tt_sky26a_analog_prj/blob/9df21a1eaa2b8f026124a4b5d497e552b142d68a/LICENSE). Respect the [benchmark warning](https://github.com/Li-Yueting/SGAnalog/blob/88e9cdb2a29ee5dd31cc791bfe772573c1d2af4d/CANARY.md). Block these families from training. |
| Hold | [CircuitNet](https://circuitnet.github.io/intro/intro.html) reports over 20,000 IC samples. The site and original data card specify BSD-3-Clause. [CircuitNet 3.0](https://huggingface.co/datasets/SKLP-EDA-LAB/CircuitNet3.0) specifies Apache-2.0 for 15,863 augmented instances. | Separate releases. Check RTL, tool output and base designs. Use congestion, timing and power features only for transfer studies. |
| Hold | [AnalogGenie](https://arxiv.org/html/2503.00205v1) describes 3,350 distinct topologies from published sources. We counted 4,152 .cir paths. MIT covers the framework and appears on the processed NumPy card. | Trace the drawings and topology sources. Do not equate processed arrays, images and source grants. |
| Hold | [PCB-Bench](https://github.com/digailab/PCB-Bench) reports about 3,700 text questions, 500 image problems and 174 OSHWHub projects. [PCBench](https://github.com/PCBench/PCBench) reports 164 boards. | No verified common grant for the first collection. MIT at the second root cannot settle every board. |
| Hold | [PCBBenchmarks](https://github.com/aspdac-submission-pcb-layout/PCBBenchmarks) has 11 routed and unrouted pairs with DSN. [Irregular-PCBBenchmark](https://github.com/caileihh/Irregular-PCBBenchmark) has 16 text cases. [CoRoNet](https://github.com/YaSuo-Cao/CoRoNet-PCB-Benchmarks) has 34 boards. | The first removed license details for review. The second lacks a verified grant. CoRoNet specifies MIT for scripts and documentation. |
| Hold | [Open Schematics](https://huggingface.co/datasets/bshada/open-schematics) labels its collection CC BY 4.0 and retains original terms. The [row count](https://datasets-server.huggingface.co/size?dataset=bshada/open-schematics) was 87,931. | Deduplicate sheets, forks and boards. Verify each original. The [BenchPCNP v2 API](https://api.figshare.com/v2/articles/30020125/versions/2) returned null license fields. Do not rely on report 2's CC BY claim. |
| Exclude | [Symbench](https://github.com/symbench/spice-datasets) has 1,907 .cir paths and reserves original rights despite a GPL text. [Xyce regression](https://github.com/Xyce/Xyce_Regression) has 4,129 .cir paths and GPL-3.0-or-later terms. | No permissive subset established. Supply independent decks to the simulator. |
| Exclude | [PCBSchemaGen](https://huggingface.co/datasets/Hzou9/PCBSchemaGen-Benchmarks/blob/main/LICENSE) has 227 JSONL tasks. MITNC-1.1 section 1 expressly covers derived fine-tuned weights. | Excluded parties and downstream restrictions prevent unrestricted release. [PCBWorld](https://github.com/LGAI-Research/PCBWorld) and [CADET](https://github.com/LGAI-Research/CADET) restrict checkpoint and output use to noncommercial purposes despite BSD code. |

### Tier C. Original examples for item 633

Start with low-voltage passive filters, amplifiers and buck converters.
Add protection and digital interfaces after the first checks pass.
Reserve mains and isolated circuits for specialist review. These examples give no authority to build or energize hardware.

1. Give the specification reviewer lawful access to each source. Record the part, revision, page, grant and permitted purpose.
   Reject restricted extraction. Use independent measurements or open specifications if the grant is insufficient.

2. Supply only approved facts with units, conditions, uncertainty and a derivation.
   Separate normal limits from absolute maximum ratings. Exclude copied tables, plots, prose, drawings, macro models and layout coordinates.
   Do not reconstruct a vendor database one value at a time.

3. Give a second engineer the approved specification alone. Create original graphs, symbols, footprints, values, models and descriptions.
   Record authorship and an express commercial grant for the generator and its outputs.

4. Freeze the template version, seed, component ranges and acceptance limits.
   Sample nominal and boundary cases for input, load, temperature, tolerance and parasitics.
   Reject impossible combinations before simulation. Keep one controlled fault per negative example.

5. Emit a flat pin graph, SPICE deck, KiCad project and expected result from the same record.
   Compare each exported netlist with the independent pin specification, with checks for polarity, supply pins and intentional opens.
   Reject unapproved includes, commands and external model files. Run the approved harness offline.

6. Check DC bias, transient response and applicable AC, noise and fault cases.
   Record solver versions, tolerances, limits, extrema and convergence. Repeat critical cases with a smaller time step.
   Compare with an independent equation or second solver. Reject missing measurements, nonfinite values and unresolved discrepancies.

7. Run ERC and compare the board with its schematic. Run the CPU clearance verifier and a separate copper connectivity check.
   Refill zones, save, reload and run KiCad 10.0.9 DRC under identical rules.
   Require zero new violations by identity and location. Preserve locks and every required connection. Require the specified fault to clear.

8. Check SI, thermal limits, EMC or field results where applicable. Record unverified behavior as unknown.
   Reject a positive example if any required check is absent. Have an independent reviewer check provenance and similarity.

9. Keep the question, revision and facts identical in a preference pair. Record the reason and grants for both answers.
   Use items 409 and 625 as referees. Exclude contradictions and ambiguous preferences. A model vote cannot certify an answer.

10. Group equivalent graphs, revisions, variants and descendants before the split.
    Start with at most 20% synthetic examples per training batch. Compare with human examples alone.
    Keep sealed families human-only. Exclude item 134's 17 boards and relatives from this work.

These equations initialize a candidate. They do not prove that a circuit works.
Use SI units. Record the model assumptions and the pass window before each run.

| Family | Initial condition or equation | Independent checks |
|---|---|---|
| Buck | Ideal continuous conduction, D = Vo / Vi. Ripple current = (Vi − Vo) D / (L f). | Check startup, line and load steps, saturation, ripple and the hot loop. |
| Boost | Ideal continuous conduction, D = 1 − Vi / Vo. | Check inrush, switch stress, diode current and discharge paths. |
| Flyback | Ideal continuous conduction, Vo / Vi = (Ns / Np) D / (1 − D). | Check flux reset, clamp stress, leakage and the isolation barrier. |
| LLC | Series resonance = 1 / (2π√(Lr Cr)). | Sweep frequency and load. Check tank current and switch voltage at turn-on. |
| PFC | Ideal bus energy change = C (Vhigh² − Vlow²) / 2. | Check line cycles, harmonics, hold-up, inrush and bus overshoot. |
| Gate drive | Mean gate current = Qg f per device. | Check peak current, dead time, overlap and loop inductance. |
| LDO | Approximate loss = (Vi − Vo) Iload + Vi Iq. | Check dropout, ESR stability, load steps and junction temperature. |
| eFuse | Capacitor current = C dV/dt. | Check hot plug, reverse flow, short circuit, trip time and safe operating area. |
| USB PD | Set voltage and current limits per contract state. | Check CC polarity, detach and loss of contract with a protocol oracle. SPICE checks only the electrical path. |
| Op amp | Ideal noninverting gain = 1 + Rf / Rg. | Check common mode, swing, loop stability and noise. |
| ADC | Ideal step = full-scale span / 2^N. | Check acquisition error, reference droop, alias limits and return currents. |
| AFE | Bound sensor offset and signal before gain. | Check bias return, interference rejection, overload recovery and leakage. |
| RF match | Reflection coefficient = (Zin − Z0) / (Zin + Z0) for real Z0. | Sweep the band with package and trace parasitics. Check return loss against a field model or measurement. |
| EMI filter | Ideal LC frequency = 1 / (2π√(LC)). | Check source and load impedance, damping, common and differential modes. Require measurement for a compliance claim. |
| Kelvin sense | Desired voltage = I Rshunt. | Add force-lead resistance. Check sense error and separate tap locations. |
| Isolation | Specify working voltage, pollution degree, material group and altitude. | Check creepage and clearance independently against applicable rules. DRC and SPICE cannot certify insulation. |

**Example acceptance record.** For an original ideal RC filter, choose 1 kΩ and 100 nF.
The predicted corner is 1,591.55 Hz. Use an ideal source and no output load.
Require a magnitude of 0.7071 ± 0.005 there.

Change the capacitor to 10 nF for a negative case.
Reject that variant against the same target. We did not simulate this case.

## Base model and device plan

Use the [previous local AI review](../local-self-learning-ai-2026-12-29/NOTES.md) for the worker and CPU comparison.
These workloads are independent experiments. Never pool memory across machines or send private examples between them.

- **Tier 1, item 624.** Compare exact graph and text retrieval with normalized vectors from
  [BGE small English v1.5](https://huggingface.co/BAAI/bge-small-en-v1.5) (MIT card, 384 dimensions)
  and [Qwen3 Embedding 0.6B](https://huggingface.co/Qwen/Qwen3-Embedding-0.6B) (Apache-2.0 card).
  Neither root supplied a separate LICENSE in our check. Obtain the applicable notices before a pack release.
  Filter by rights and family before the search. Measure recall at five against a full scan and verify every pin citation.

- **Tier 2, items 626 to 631.** Train from scratch on approved pre-decision graphs.
  Use part, pin, net and tile nodes. Try three rounds of mean aggregation with 64 channels and a two-layer score head.
  Compare a linear model, a tree model and the unchanged heuristic.
  Use fixed masks and bounded neighborhoods for an ONNX export or an equivalent MLX implementation.

  Compare logits, ranks and IDs with CPU results. Resolve close ranks on the CPU.
  Exclude later conflicts from features. Use them only as labels. The CPU checks each legal action on a separate board copy.

- **Tier 3, items 632 and 633.** Start with [Qwen3-4B-Instruct-2507](https://huggingface.co/Qwen/Qwen3-4B-Instruct-2507/blob/main/LICENSE).
  Compare [Qwen3-4B-Base](https://huggingface.co/Qwen/Qwen3-4B-Base/blob/main/LICENSE) separately for domain adaptation.
  Use [Qwen2.5-1.5B-Instruct](https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct/blob/main/LICENSE) as the small control.

  The manifest also pins Qwen3 1.7B, 4B and 8B. We read each of the six Apache-2.0 texts and cards.
  Base and instruction checkpoints require distinct adapters, tokenizers or chat templates as applicable.

| Machine | First experiment | Qualification boundary |
|---|---|---|
| Apple M5 Max | Use MLX on Metal. Start with the small control. Compare 4B LoRA and four-bit QLoRA if memory permits. | Read actual free unified memory. The [MLX LM guide](https://raw.githubusercontent.com/ml-explore/mlx-lm/main/mlx_lm/LORA.md) lists Qwen2. Verify Qwen3 and the preference loss separately. Check memory pressure and pause on editor activity. |
| ub-5, RX 7900 XTX, 24 GB | Use Linux ROCm HIP and PyTorch. Run the 4B supervised control, then DPO. Try 8B only after a memory check. | [AMD Linux matrix](https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/compatibility/compatibilityrad/native_linux/native_linux_compatibility.html) lists the card and PyTorch 2.9.1 with ROCm 7.2.1. Check the installed OS and driver. Prove the four-bit backward operation before QLoRA. |
| StudyPC, RX 9070 XT, 16 GB | Use CPU reference tests, ONNX inference and adapter replay first. Try 1.5B LoRA only on a supported training system. | [Windows matrix](https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/compatibility/compatibilityrad/windows/windows_compatibility.html) lists PyTorch 2.9 and Python 3.12. [AMD limitations](https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/limitations/limitationsrad.html) exclude Windows ML training for 7.2. Check a newer stack or a separate supported Linux installation before training. |

These are specific documented combinations. We did not verify the installed stacks or measure speed.
Check [current AMD documentation](https://rocm.docs.amd.com/projects/ai-ecosystem/en/latest/frameworks/pytorch/install.html) for each new stack.
Four billion parameters require about 8 GB at 16 bits or 2 GB at four bits before overhead.
Allow additional memory for quantization scales, activations, gradients, optimizer state and the reference policy.

1. Pin the tokenizer, template, base digest, runtime, device, precision, data split and seed.
   Start with batch size 1, 512 tokens, rank 8, scale parameter 16 and query and value projections.
   Treat these values and the 20% cap as trial choices.

2. Compare [LoRA](https://arxiv.org/abs/2106.09685) and [QLoRA](https://arxiv.org/abs/2305.14314) on identical examples.
   Compare [DPO](https://arxiv.org/abs/2305.18290) with continued supervised adaptation from the same approved parent.
   Cache frozen reference log probabilities locally for the exact token sequences. Check masks and pair order.

3. Require separate consent for each job. Limit steps, memory, disk and power.
   Check the forward result, finite gradients, one optimizer step and an unchanged base hash.
   Reload in a fresh offline worker. Check CPU replay and interruption, memory exhaustion and revocation.

4. Reject unsupported operations. Never replace the base or device silently.
   Compare tensor names, transposes, scales, quantization and scores after each conversion.
   A shared file extension cannot prove MLX and PyTorch compatibility.

## Model pack release and sharing plan

Keep the current nine CLI, plugin and PCM archives unchanged.
Publish optional versioned packs separately from the core archives.
A tiny Tier 2 model can fit inside a CLI archive, but each copy adds notice, update and revocation work.
Start with one optional Tier 2 pack even for a small model. Supply a different Tier 3 pack for each base.

1. Put the Tier 2 graph, tensors, feature schema, normalization, masks and reference vectors in its pack.
   Put only adapter tensors, configuration and test vectors in the Tier 3 pack.
   Keep base weights separate. Require an exact local base and tokenizer match. Permit an offline file import.

2. Include an artifact manifest, licenses, NOTICE files, credits, changes, model card, limits and evaluation summary.
   Record file sizes, SHA-256 values, pack version, worker compatibility, input revisions, grants and parent hashes.
   Exclude source boards, prompts with private facts, logs and optimizer state.

3. Sign the manifest with the release key. Verify the signature against an independent trust anchor before use.
   Check every size and digest. Reject extra files, path escapes, executable code and unsupported operators.
   Stage the pack inactive. Verify offline load, CPU replay and rollback before an atomic switch.

4. Freeze the shared adapter. Train a private delta against that exact base and shared adapter pair.
   For compatible projections, add both scaled low-rank updates to the frozen projection.
   If the runtime supports only one adapter, qualify a local combined copy or keep the shared version alone.
   Never publish the combined copy. Keep each user's grants, checkpoints and derived indexes local.

5. Bind private updates to both parent hashes. Disable descendants after a parent change or revocation.
   Restore the last approved compatible set or disable advice. Recheck consent before a restart.
   Supply a signed offline revocation list. A disconnected installation needs a new list to learn of a withdrawal.

6. Apply item 634 to the full combination. Freeze the primary metric, sample size, confidence rule and resource limits first.
   Compare the base, identical retrieval, current version and candidate on fresh sealed families.
   Compare routing advice with unchanged CPU and fixed heuristic trials. Report paired uncertainty by family.

7. Check for memorized source fragments, private markers, incorrect citations and unsafe refusals.
   Require no loss of correct transfers, connectivity, DRC or default session identity.
   Retire the sealed set after one decision. Keep the prior version for a tie or insufficient evidence.

Before release, resolve each file grant, inspect embedded assets, reproduce the electrical checks and qualify each device.
This archive supplies research and a review queue. It contains no model, circuit corpus or release authorization.
