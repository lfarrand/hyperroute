# Independent region labels (item 175)

Freeze this file and labels.json before the first comparison. Never pass the labels to the
classifier. Use only the calibration split for development. Keep the verification split for
the final check. The programmer layouts stay together. The four fb_t2q variants also stay
together. They count as four files but only one design.

These are selected circuit anchors. They are not a complete engineering review of any board.
For the demos, check the named sheets in the KiCad 10.0.9 demo directory. For KRT, check
device values and the physical pad connections in the recorded board. The KRT set has no
schematics here. A package name alone cannot identify its function. Each evidence field gives
the reason for the labels. No classifier results, inferred groups or weights supply labels.

Each region has a domain and a space-separated list of part references. Each listed part
has that domain. The net map gives independent electrical roles. Use 'ambiguous' when two
roles apply and 'unknown' when the source gives too little information. The excluded map
records these decisions for parts. All other unlisted parts and nets lack a label. Do not
give them credit. The empty fixture has no electrical evidence. Keep it outside both splits.

For each labelled part compare the domain of its assigned block. Count absent predictions
and blocks without evidence as unclassified misses. For each region require all its anchors
in one block of the right kind with no anchor from another region. Ignore unlabelled members.
For nets compare the reported role. Report each miss and the numerator and denominator per
board. Compare the combined verification part fraction with the proposed 90% target.
This is a check of the selected anchors only. Report the calibration fraction separately.

## Motor channels for item 96

Read each channels row as the motor connector followed by the four drivers in phase order
A, B, C, D. Check pins 1 through 4 against /OUT_<channel>_PHASE_<phase>. Pin 5 supplies
12 V. The TPL7407L outputs switch the coils. The /MOTOR_ inputs are logic controls.
B and E each use two drivers. Do not force each driver into a single motor channel.
The two power groups share no driver. Use `splitflap_driver` for calibration only.

### Separate motor verification

[Buildbotics labels](buildbotics.json) cover four independent channels on one other design.
Keep this board out of calibration. Do not add it to the frozen 29 boards or their scores.
We froze the labels at `d9fc1ed5` before the [independent check](buildbotics-results.md).

Item 133 identifies the [Koppar Zap25 manifest](https://github.com/Koppar-AI/autorouter-bench/blob/ac4b16dadfe6750e19af892acbb10242c1d2c8e9/boards/manifest-zap25.json).
Use its `buildbotics-controller` entry (Buildbotics LLC, CERN-OHL-S-2.0).
The SHA-256 of the board matched [the published checksum](https://github.com/Koppar-AI/autorouter-bench/blob/ac4b16dadfe6750e19af892acbb10242c1d2c8e9/boards/checksums.json).
The labels give the exact board URL and hash. Keep the board outside this repository.

Use the pad connections to check the labels. For each channel, read `controller_pins`
in STEP, DIR and chip-select order. Trace STEP and DIR from U3 through the two
SN74AHC1G125 buffers (input 2, output 4) to driver pins 10 and 11. Trace chip select
directly to pin 16. The drivers share an enable signal. It cannot identify a channel.

Read each output list in connector pin order 1 to 4 (AOUT1, AOUT2, BOUT1, BOUT2).
Each output connects to a DRV8711 pin and to the midpoint of a dual MOSFET.
Check each high-side gate directly and each low-side gate through its listed resistor.
The resistor identifies the path. It has no part label.

The pin check confirmed all 16 outputs and 12 control nets. The four power regions
contain 24 parts. The digital region contains U3 and eight buffers. Production and the unchanged
item 96 control trial both matched 33/33 parts, 4/5 groups and 4/28 nets. The trial
found no paths. The motor qualification gate stays open.
The [synthetic controls](refdes-controls.md) separate the duplicate reference
check from the circuit requirements.

## Switch nodes for item 102

Check the switch pin and the inductor terminal on the same net. On the programmer also
check the Schottky anode. The motor outputs switch loads, but are not buck converters.
The labels specify function only. They give no allowable loop area or detour limit.

## Results on 19 December 2026

The [per-board results](results.md) list all 110 disagreements. Of these, 41 concern
parts, 31 concern regions and 38 concern nets. The verification split matched 49 of
66 labelled parts (74.2%), 20 of 35 regions and 46 of 54 nets. The calibration split
matched 34 of 58 parts, 8 of 24 regions and 48 of 78 nets. Neither part score meets
90%. There are 124 scored parts among 1,926 footprints. The sample selects known
circuits. Do not extrapolate these fractions to the other parts.

The five boards without part labels are cap_chain and the four qfn cases.
The CSI pair still has clock labels. A label marked unknown can describe a track
outside the classifier input. On qfn_underpad_coupling, FOREIGN has a segment
but no pad. The source has one unknown net and the classifier sees eight other
nets. The totals count classifier inputs. The unknown and ambiguous columns count
source decisions. For nets, the comparison uses the reported role, including the
default digital role. For parts, a block with no evidence cannot earn a match.

On splitflap_driver the classifier returned mixed for all 16 selected parts.
It called all 24 driver inputs switching nodes. It also called the latch input
a digital signal. The 24 switched outputs, the clock and three rails matched.
These results do not change the earlier repeatability check. They do not qualify
the motor thresholds. No thresholds or labels changed after the first comparison.

## Repeat the check

Use the board files and companion rules from the same revision. The first commit
with the labels was `a9afbf8766e44fffd9b8f71647d8dccb119a78a3`. The command
below used `5382e3615b3f2fb9bc0bbe0902742fa1e0f79842`, built with Visual Studio
18 2026, x64 Debug, on Windows. KiCad CLI and pcbnew both reported 10.0.9.
The check uses the native reader. It does not route or measure speed.

```powershell
python tools/region_agreement.py --router C:/build/Debug/hyperroute.exe --demos "C:/Program Files/KiCad/10.0/share/kicad/demos" --out C:/build/regions
```

Use your build path. The tool runs the read-only command twice for each input.
It compares both JSON reports and SVG files byte for byte. It also parses each SVG.
Compare the output files with [results.md](results.md) and [svg.sha256](svg.sha256).
The manifest covers the 29 boards and the [fixture without evidence](empty.svg).
Keep the board drawings local. See the [KRT licence notes](../corpus/krt/README.md).

The [mixed fixture](mixed.svg) is synthetic. Its group conflicts with the motor
hint. The explicit reference takes priority. The back part is DNP. To reproduce
this example from this directory, run the following command.

```powershell
hyperroute --pcb-in mixed.kicad_pcb --floorplan mixed.json --floorplan-svg example.svg
```

## Clean-room motor verification fixture

[motor_hbridge.kicad_pcb](motor_hbridge.kicad_pcb) is a clean-room two-channel motor-driver
board with [independent frozen labels](motor_hbridge.json) and a [reproducible drawing](motor_hbridge.svg).
Channel 0 is an H-bridge (`U2` DRV8701, `Q1`, `Q2`, `R1`, `J1`). Channel 1 is a three-phase
BLDC stage (`U3` DRV8305, `Q3`, `Q4`, `Q5`, `J2`). `U1`, `U4` (back side) and `R2` (back side, DNP)
form the digital controller. `J3` is marked ambiguous (power rails and `UART_TX`), `X1` and
`SPARE_BUS` are marked unknown, and `H1` and `H2` are mounting holes with no net evidence.
Keep this fixture separate from the frozen 29-board split.

The read-only preview matched `13/13` parts, `3/3` regions and `8/14` nets, with `1/0` ambiguous,
`1/1` unknown, `0/0/0` unclassified and `3` parts without evidence (`J3`, `H1`, `H2`). Repeat
exports produced identical SVG SHA-256 `4959bb60b66e2443ec57a0c4b99b17a9b8b1b84662ac0e1910115afba99c3a33`.
All six net disagreements match the known untuned rules:

- `/CH0/PWM`, `/CH0/DIR` and `/CH1/PWM_U` (`control_or_enable` reported as `digital_signal`):
  the untuned control-token list checks `EN` (which matched `/CH1/EN`) and omits `PWM` and `DIR`.
- `/CH0/OUT_A` and `/CH0/OUT_B` (`switching_node` reported as `digital_signal`): no inductor
  connects to the output nets, and the net names omit `PHASE` (unlike `/CH1/PHASE_U`,
  `/CH1/PHASE_V` and `/CH1/PHASE_W`, which matched).
- `UART_TX` (`digital_signal` reported as `control_or_enable`): the untuned token rule classifies
  the signal name as control.

## Root causes of disagreements on the frozen 29-board split

The untuned verification split reached `49/66` labelled parts (`74.2%`, 17 part misses below
item 47's proposed `90%` bar). Do not tune thresholds on the verification split. Items 96 and
102 must calibrate on the calibration split only. Every disagreement in [results.md](results.md)
falls into one of six root-cause classes:

| Root cause | Verification split misses | Calibration split misses |
|---|---|---|
| **1. Power/digital cross-domain mixing** (sheet or cluster mixes power switch/inductor with digital controller, or high-power/bus signals push ratio past the `mixed` threshold) | `video` parts `U1`, `U11` (`digital` -> `mixed`, region `pci`); `rp2350_fpga_eensy_prePlane` parts `U7`, `L2`, `L1` (`power` -> `mixed`) and `U1`, `U6` (`digital` -> `mixed`, regions `regulator`, `coreSupply`, `logic`) | `splitflap_driver` all 16 parts (`U2`, `U6`, `J3`, `J5`, `J6`, `U8`, `U10`, `J7`, `J12`, `J13`, `U1`, `U5`, `U7`, `U9`, `U4`, `U3` -> `mixed`, 5 regions merged across driver/shift boundaries) |
| **2. Missing part-value / domain cues** (vacuum tubes, linear/switching regulators, chargers or analog filter inductors lack keyword coverage and default to `digital` or `power`) | `ecc83-pp` `U1`, `R1`, `R2` (`analog_rf` -> `digital`, region `amplifier`); `video` `U20`, `L1`, `L6` (`analog_rf` -> `power`, region `modulator`); `kit-dev-coldfire-xilinx_5213` `U102` (`digital` -> `power`, region `cpu`); `watchy` `U3` (`power` -> `digital`, region `charger`) | `esp_prog` `U2` (`power` -> `digital`, region `supply`); `orangecrab_ext_pll` `U1`, `L1`, `U2`, `L2`, `U5` (`power` -> `digital`, regions `core`, `io`, `charger`); `flat_hierarchy` `U2` (`digital` -> `power`) |
| **3. Parts placed in blocks with no evidence** (single-part or rail-only regulator clusters fail `has_evidence` and count as `unclassified`) | `tigard` `U1`, `U2` (`power` -> `unclassified`, region `supplies`) | `complex_hierarchy` `U101` (`power` -> `unclassified`, region `supply`) |
| **4. Over-split digital regions** (unconnected or weakly coupled logic ICs on one sheet split into separate digital blocks) | `haasoscope_pro_max_test` (`logic` split into `U3 / U1 / U2`); `lvds_converter_dualclk` (`receiver` split into `IC2 IC3 / IC4`); `tigard` (`bus` split into `U5 / U6`) | `interf_u` (`bus` split into `U1 U3 / U2`); `pic_programmer` (`programmer` split into `U1 / U2`); `sonde_u` (`buffers` split into `U1 / U2`) |
| **5. Over-merged power regions** (separate rails or converters share a common sheet/rail and merge into one power block) | `ulx3s` (`core`, `aux`, `io` merged into `L1 L2 L3 U3 U4 U5`) | `flat_hierarchy` (`boost`, `linear`, `programmer` merged into `D10 L1 U2 U3 U4`) |
| **6. Net-role token and topology gaps** (unnamed or generic `Net-(...)` switch/analog nets, missing `EECLK`/`LATCH` tokens, or motor control nets misread as `switching_node`) | `ecc83-pp` `Net-(U1A-G)`, `multichannel_mixer-unrouted` `/CH1/OUT`, `video` `/modul/CHROM`, `watchy` `Net-(AE1-FEED)` (`analog_or_rf` -> `digital_signal`); `tigard` `/EECLK` (`clock_or_high_speed` -> `digital_signal`); `ulx3s` `/power/L1`–`/power/L3` (`switching_node` -> `digital_signal`) | `complex_hierarchy` `Vpil_0_3,3V` (`analog_or_rf` -> `power_rail`); `pic_programmer` `Net-(D10-A)`, `orangecrab_ext_pll` `Net-(L1-Pad1)`–`Net-(L3-Pad1)` (`switching_node` -> `digital_signal`); `splitflap_driver` `/LATCH_IN` (`control_or_enable` -> `digital_signal`) and 24 `/MOTOR_*_PHASE_*` inputs (`control_or_enable` -> `switching_node`) |
