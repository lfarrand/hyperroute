# Offline EM validation, version 1

Run `python tools/em3d_validation.py --router <path-to-hyperroute>` from the repository root.
The [manifest](manifest.json) gives the origin, tier, licence and SHA-256 of each input.
The [Apache License 2.0](../../../bench/corpus/power/LICENSE) applies to these fixture data.
The harness checks the reviewed manifest before it uses any file. Review new sources,
licences and limits before changing the manifest hash in the harness.

## 1. Analytical references

The zero-thickness, lossless microstrip uses the wide-strip approximation.
With width divided by height `u >= 1`, use
`e = (er + 1 + (er - 1) / sqrt(1 + 12/u)) / 2` and
`Z0 = 120 pi / (sqrt(e) (u + 1.393 + 0.667 ln(u + 1.444)))`.
Solve for 50 ohms. For the matched line, the reference S21 is
`exp(-j 2 pi f length sqrt(e) / c)`. The harness uses the line ABCD matrix.

For the series RLC circuit between 50 ohm ports, use the voltage divider with a
100 ohm source and load total. The transmitted wave is `100 / (100 + Z)`.
The reflected wave is one minus that value. The reference pairs are real and
imaginary parts rounded to nine decimal places. The absolute limits allow for
this rounding. The passivity limit applies to the largest singular value above one.

## 2. Antmicro short stub

Antmicro, copyright 2023. Both CSV files are unchanged. The [board project](https://github.com/antmicro/signal-integrity-test-board/blob/de0b5922c372481bb146cbd1d0a9f3b7e97c124a/README.md)
and [gerber2ems](https://github.com/antmicro/gerber2ems/blob/487f5478ff29cb54a08aacdbd948753000ba0773/README.md)
specify Apache-2.0. The latter identifies the short-stub example and its VNA file.
The [port configuration](https://github.com/antmicro/gerber2ems/blob/487f5478ff29cb54a08aacdbd948753000ba0773/examples/stub_short/simulation.json)
uses 50 ohms.

Use the first excited port. Interpolate the simulated magnitude |S00| linearly
at the VNA frequencies in the common band. Convert MHz to Hz. Compare with
`hypot(re(S11), im(S11))`. Do not extrapolate. The VNA file has no S21.
It does not identify the calibration method or reference plane. Apply no
additional de-embedding or phase correction. Compare magnitudes only.
The RMS and maximum differences are descriptive. Neither the measurement
uncertainty nor a simulation uncertainty band is available for this pair.

## 3. Phase A and the reconstructed circuit

Use the [original board and notice](../../../bench/corpus/power/README.md) from
mjbots Robotic Systems LLC. The silkscreen identifies moteus-c1 r1.2.
The cutout spans x = 156.5 to 166 mm and y = 85 to 95 mm. C19 provides the
local supply and return. Q1 and Q2 provide the high and low gate ports.
Assume 20 micrometres of barrel plating and 2 mm of air.
The exporter rejects copper graphics on the whole board. The temporary copy
omits the seven net-tie polygons on NT1 through NT7. All end before x = 156.5 mm.
The harness checks the hash of this copy. It leaves the original board intact.

[Near Field Notes 91 and 4](../../../docs/research/nearfieldnotes-circuit-vs-field-sim-2026-12-27/NOTES.md)
describe a simulated drop of about 21 to 23 V when the damping rises from
0.3 to 3 ohms. This independent deck uses the 1.83 nH estimate at 150 MHz
from Note 91, 48 V and 10 A. The cutout check does not extract this inductance.
The synthetic VDMOS and 200 pF output branches follow the assumptions in
[item 564](../../test_switching_stress.cpp). The drive is a 10 V pulse through
4 ohms with 40 ns dead time. A 1 nH gate trace adds 0.1 ohm on the high side.
The 150 V model breakdown lets the simulation show overshoot beyond 80 V.
This model cannot establish a safe operating voltage.

Run each damping value with maximum steps of 50 ps and 25 ps.
Take the larger peak across the two switches. Require a change of at most
0.1 V on refinement at each damping value. Check the drop at 25 ps against
21 V with a 6 V model tolerance. This regression limit permits the different
clamp and device assumptions and still rejects a weak or reversed response.
The voltage range covers only the two damping assumptions. No hardware
measurements enter this check.
