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
The two power groups share no driver. Only splitflap_driver supplies this evidence.
Obtain another independent motor design before claiming motor verification.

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
