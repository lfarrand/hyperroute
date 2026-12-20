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
