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
