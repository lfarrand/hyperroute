# Ceramic capacitors under load

Source review on 27 December 2026. The [prompt](PROMPT.txt) and the [Parallel report](REPORT.md)
record the external search. We checked the files separately. Use the checks below for decisions.

## Decision

Proceed with three optional CPU tests in [Phase BO](../../PLAN.md#4-the-items).
Use the charge law for a load step (554), measured terminal impedance for an AC sweep (555)
and the current in each part for a heat calculation (556). Each item has a separate rejection test.
Do not install the upstream binary, import its package values as part data or require a commercial simulator.
Do not change a route, a voltage rating or a production limit on the strength of a plot.

## Source and rights

- We cloned [neurois3/capacitor-mlcc-verilog-a-models](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/tree/810f289a52cc2905bd07c34743c2011da3937855)
  outside this checkout. The only remote branch was `main` at `810f289a52cc2905bd07c34743c2011da3937855`.
  Its parent was `d1a7e0c6fea07277254c238a441ed2f5c2f645b9`. Both commits have the date 27 December 2026.
  The remote had no tags. The [public releases API](https://api.github.com/repos/neurois3/capacitor-mlcc-verilog-a-models/releases)
  returned HTTP 200 and an empty list. These checks apply at the time of the review.
- The [MIT licence](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/810f289a52cc2905bd07c34743c2011da3937855/LICENSE)
  gives the notice `Copyright (c) 2026 ペE`. It permits use, modification, distribution and sublicensing.
  It is compatible with HyperRoute's [AGPL-3.0-or-later licence](../../../README.md).
  Keep the copyright and permission notices with copies or substantial portions. The AGPL obligations for
  HyperRoute remain. Check the rights for vendor data and tools separately.
- Write the implementation from circuit laws and original test cases. Do not copy code, binaries, plots,
  model decks or vendor curves. Keep user data local. Record the source revision, data hash, use rights,
  part number, case, units, test conditions and uncertainty. Exclude data without redistribution rights from fixtures.

## What the 16 files contain

The [README](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/810f289a52cc2905bd07c34743c2011da3937855/README.md)
calls the models generic. The other administrative files are `LICENSE`, `.gitattributes` and `.gitignore`.

The [only device source](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/810f289a52cc2905bd07c34743c2011da3937855/verilog-a/capacitor_mlcc.va#L6-L55)
is `verilog-a/capacitor_mlcc.va`. Module `capacitor_mlcc` has pins `p1`, `p2` and `gnd`.
Each terminal has a series wire inductance. Each internal pad has a capacitance to `gnd`.
The series path between the pads contains the dielectric, a resistor and an inductor.
All ten parameters are real instance parameters. Only `c` must be positive. The other nine permit zero.

| Parameter | Unit | Default | Function |
|---|---|---|---|
| `c` | F | 1e-12 | Capacitance at zero bias |
| `ls` | H | 0 | Series inductance of the part |
| `rmetal` | ohm | 0 | Electrode resistance |
| `tan_d` | 1 | 0 | Loss tangent for the resistance estimate |
| `v0` | V | 0 | Bias scale. Zero selects the linear law. |
| `cinf` | F | 0 | Capacitance at infinite bias for positive `v0` |
| `cpad1`, `cpad2` | F | 0 each | Capacitance from each pad to the reference |
| `lwire1`, `lwire2` | H | 0 each | Inductance of each connection |

Let `v` be the voltage across the dielectric. Lines 36 to 51 give these relations.

- If `v0 = 0`, charge is `Q = c v`. Otherwise `Q = cinf v + (c - cinf) v0 atan(v/v0)`.
  Current is `dQ/dt`. Differentiation gives `Cd = cinf + (c - cinf)/(1 + (v/v0)^2)` for positive `v0`.
  The limits permit `cinf > c`. A decrease with bias is not mandatory.
- Series resistance is `Rs = rmetal + tan_d sqrt(ls/c)`. It stays constant with voltage and frequency.
  The second term estimates loss at the ideal zero-bias series resonance. It vanishes for zero `ls`.
  For positive `ls`, the ideal branch resonance is `1/(2 pi sqrt(ls Cd))`.
  The pad and wire elements can move the terminal minimum.
- Each inductor uses `V = L dI/dt`. Each pad uses `I = C dV/dt`.
  There is no leakage path, temperature input, aging state, hysteresis, dielectric relaxation spectrum,
  thermal feedback or separate AC amplitude law. A nonlinear charge law can generate harmonics.
  It cannot by itself establish the measured loss at each ripple amplitude.

The [loader](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/810f289a52cc2905bd07c34743c2011da3937855/pre_osdi_capacitor_mlcc_models.spice)
is `pre_osdi_capacitor_mlcc_models.spice`. It sets `rmetal` to 30 milliohms and `tan_d` to 0.07.
For `c0201`, `c0402` and `c0603`, the series inductances are 250, 380 and 570 pH respectively.
Each pad has 24, 54 or 121.5 fF respectively. No preset selects a dielectric class or a DC bias curve.

[compile.bat](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/810f289a52cc2905bd07c34743c2011da3937855/compile.bat)
calls OpenVAF for each source. It also deletes other file types in its output directory.
The supplied `osdi/capacitor_mlcc.osdi` has a Windows x86-64 PE header.
The loader uses the ngspice `pre_osdi` command with a relative path. Check the working directory.
The [OpenVAF guide](https://openvaf.semimod.de/docs/getting-started/usage) describes this interface.
The repository gives no version matrix, build log or binary reproducibility test.
We did not execute the script or load the binary. We found no Xyce, Spectre or Qucs-S deck,
build target or test result. A front end that calls ngspice would still need a compatible engine and library.

## Evidence and numerical checks

Each of the four [example decks](https://github.com/neurois3/capacitor-mlcc-verilog-a-models/tree/810f289a52cc2905bd07c34743c2011da3937855/examples)
has a PNG with the same base name in `screenshots/`.

- `z11_vs_freq_0201_0603metric.spice`, `z11_vs_freq_0402_1005metric.spice` and
  `z11_vs_freq_0603_1608metric.spice` plot the magnitude of voltage divided by current.
  Each sweeps 1 MHz to 10 GHz at 1000 points per decade for 10, 22, 47, 100, 220, 470 and 1000 pF.
  The sweep limits do not establish a valid frequency band.
- `capacitance_vs_dc_bias.spice` uses `c0603`, 1 microfarad, `v0 = 9.5 V` and `cinf = 0.05 microfarad`.
  It changes the DC bias from 0 to 50 V in 501 steps including both endpoints.
  Each AC solution at 1 kHz gives the magnitude of the imaginary part of input admittance divided by angular frequency.
  The AC source of 1 V sets the scale of a linear calculation. It gives no large signal ripple test.

We evaluated the equations independently in double precision. Values below exclude the pads and wires.

| Bias (V) | Cd (microfarads) | Q (microcoulombs) | Q/v (microfarads) | Ideal series resonance (MHz) |
|---:|---:|---:|---:|---:|
| 0 | 1.000000 | 0 | Undefined | 6.6663 |
| 9.5 | 0.525000 | 7.563218 | 0.796128 | 9.2003 |
| 50 | 0.083100 | 14.981885 | 0.299638 | 23.1250 |

At each of the 501 points we used a central difference of charge with a 0.0001 V increment.
The largest relative error against the derivative was below `2e-10`. The series resistance was 31.6712 milliohms.
At 1 kHz we added the input pad admittance to the inverse series impedance. The other pad was grounded.
The largest difference between the resulting apparent capacitance and Cd was below 0.00015%.
These checks test the equations. They give no simulator or hardware accuracy figure.
There is no measured reference set, part number, residual plot, automated acceptance limit or transient test upstream.

## Use the correct data for the part

The [TDK code guide](https://product.tdk.com/en/contact/faq/capacitors-0051.html) and
[TDK catalogue](https://product.tdk.com/system/files/dam/doc/product/capacitor/ceramic/mlcc/catalog/mlcc_commercial_midvoltage_en.pdf)
give the temperature characteristics below. Apply the limits at the specified test conditions.

| Code | Class | Temperature range in degrees Celsius | Temperature characteristic |
|---|---|---|---|
| C0G | I | -55 to +125 | 0 ±30 ppm/K |
| X5R | II | -55 to +85 | ±15% |
| X7R | II | -55 to +125 | ±15% |
| X7S | II | -55 to +125 | ±22% |

These codes give no guaranteed retention at the working voltage. Do not infer ESR, ESL or a bias scale from the code.
[Murata's measurement conditions](https://ds.murata.com/simsurfing_data/pdf/en-us/mlcc/sim_mlcc_measuringcond_e.pdf)
show little DC bias change for C0G and a change for X5R. Check the exact part.
[AC amplitude](https://article.murata.com/en-global/article/voltage-characteristics-of-electrostatic-capacitance)
can increase or decrease the apparent capacitance. Do not multiply separate typical curves to create a guaranteed minimum.
For Class II, record hours since the last heat treatment, the reference time and the specified loss per decade of time.
[KEMET](https://www.kemet.com/en/us/capacitors/ceramic/ceramics-faq.html) describes aging.
[Murata](https://www.murata.com/en-global/support/faqs/capacitor/ceramiccapacitor/char/0006)
describes the effect of heating above the Curie temperature. Do not use one aging rate for a complete class.

### From measurements to an offline model

1. Select the exact part and operating conditions. Keep differential capacitance, charge divided by voltage
   and apparent AC capacitance as distinct quantities. Require evidence for each conversion.
   Use only a reversible curve for the charge model. Set a charge reference and integrate the curve.
   Never use `Q(v) = v Cd(v)` for a variable differential capacitance.
2. Reserve independent frequencies, bias points and a second sweep before fitting.
   For a calibrated one-port with real reference impedance `Z0`, use `Z = Z0 (1 + S11)/(1 - S11)`.
   For an ideal shunt between equal matched ports, use `Z = Z0 S21/[2 (1 - S21)]`.
   Verify the fixture topology first. Reject a singular or ill-conditioned conversion.
   [Keysight](https://www.keysight.com/content/dam/keysight/en/doc/gate/application-notes/5980-2784.pdf)
   explains how to remove both fixture halves. A measured assembly can include pads, vias and traces.
   Remove them to the part terminals or reject the data for a part model.
3. Estimate capacitance below resonance and inductance above it only where one reactance dominates.
   Use the real part near resonance to estimate series resistance. Compare a positive series RLC fit with a complex table.
   Use both real and imaginary residuals, fixed weights from measurement uncertainty and a fixed sample order.
   Report the largest relative complex error, resonance shift and rail peak error on the reserved data.
   [TDK](https://product.tdk.com/system/files/dam/tvcl/mlcc_model_en.pdf) distinguishes its simple,
   frequency dependent and DC bias models. A good fit at one resonance does not qualify the rest of the band.
4. A nonnegative real part at the samples cannot prove causality or passivity between samples.
   Keep the table in AC analysis. A transient extension needs a stable passive realization and independent time traces.
   For a lossless reversible capacitor check `E = integral(v dQ)`. For a cycle, check the change in stored energy
   against terminal work and losses. Test both polarities and refine the step to separate numerical loss from physical loss.
   [Analog Devices](https://www.analog.com/en/resources/analog-dialogue/raqs/raq-issue-192.html)
   explains the charge formulation.
5. Use RMS phasors at each frequency. Sum currents with their phases before calculating the loss.
   Use only part resistance for the heat in the part. Send board loss to the board once.
   [Murata's heat tests](https://article.murata.com/en-global/article/heat-generation-characteristics-capacitors-measurement)
   and [ripple guidance](https://www.murata.com/en-us/support/faqs/capacitor/ceramiccapacitor/char/0001)
   show why a current limit needs the actual installation. A thermal estimate cannot certify the assembly.

## Comparison with HyperRoute

We checked the 553 numbered rows and sections of [the plan](../../PLAN.md) at
`00524c691c46a4eb3b4d6fb77eb1df4a150f9ace`. We searched the full text for capacitors, bias, loss,
charge, ratings, thermal limits, impedance, SPICE and network data. We checked the related sections and source files.
The table separates existing work from new work.

| Items | Existing work and limits |
|---|---|
| 43, 157, 481 | Part records, local data sheets and checks against a specific page. Reuse these sources. Do not add a data service. |
| 44, 45, 48, 152, 156 | Power estimates, board heat, placement and thermal paths. Use 45 for heat flow. None calculates capacitor current sharing by harmonic. |
| 192, 205, 308, 328, 334, 380 | Power zones, bypass paths, return checks, placement, cracking risk and converter input checks. Keep geometry and type checks separate. |
| 342, 343 | Passive ratings, bias retention, rail impedance and mounting inductance. Keep the existing scalar analyses. |
| 403, 404, 405 | Parasitic extraction, CPU simulation and GPU acceleration. Reuse the terminal mapping. No second solver or GPU project is necessary. |
| 407 | Plane resonance and step droop. Use its ports and load case. The staged branches use constant capacitance. |
| 479, 480 | Optional ngspice network, pole and distortion analyses and local IBIS buffers. Neither defines an MLCC device. |
| 507, 513 | Tolerance intervals, current cuts, waveform measurements, value selection and model checks. These do not specify charge or frequency dependent branch loss. |
| 515, 537, 540, 541, 542, 543, 544 | Field extraction, antenna feed, port data, coupon error, coupling, radiation balance and matching sensitivity. Reuse measurement checks. Item 544 concerns antenna matching. |

### Source checks at the base

- [Part data](../../../src/part_data.cpp) reads the optional curve and checks its source and qualification.
  `capacitance_at_dc_bias_f` uses the voltage magnitude and linear interpolation inside the data range.
  [Passive ratings](../../../src/passive_ratings.cpp) lines 477 to 524 report the retention ratio and conditions.
  The curve has no field that identifies a differential charge law. Keep old records valid for item 342.
- [Rail impedance](../../../src/pdn_impedance.cpp) lines 1819 to 1894 select one effective capacitance,
  `dc_resistance_ohm` or an ESR estimate, and `esl_h` or a package estimate. The code adds mounting terms.
  Lines 1319 to 1322 use these constants for the sweep. The exported deck also uses a fixed capacitor.
- [CPU SPICE](../../../src/spice_sim.cpp) lines 360 to 364 use `s C`.
  Lines 407 to 410 use the previous voltage times `C/dt`. A nonlinear step needs the change in charge
  and an updated matrix at each iteration. Keep the linear factorization path for linear devices.
  Item 404 already offers local ngspice. Use an independent explicit deck for an optional comparison.
  Record engine version, tolerances, inputs and residuals. Refuse unsupported analyses.

### Separate check of Merge Train 21

The base does not contain `src/pdn_cavity.cpp`. We read commit
`c7fa38b042ce07e3b22deb61413813cc7284a241` with Git. Items 407, 479 and 480 remain in progress at the base.
In that revision, `src/pdn_cavity.cpp` lines 337 to 339 add the part and mount at each AC port.
Lines 450 to 453 add the part to the extracted network with a constant capacitor.
Do not add the mount again to that extracted circuit. In `src/spice_sim.cpp` lines 976 to 983,
the optional engine tests each analysis separately. This check does not establish OSDI support.
The new lanes use only files present at the base.

## Why the three tests are separate

- **554, load step.** For `Cd = 2 - 0.5 v` in microfarads over 0 to 2 V, charge in microcoulombs
  is `2 v - 0.25 v^2`. At 2 V the charge is 3 microcoulombs. Remove 1 microcoulomb.
  The voltage falls to 1.171573 V. A fixed 1 microfarad predicts 1 V. This is a calculated test case.
- **555, AC rail peak.** A second passive loss branch can change the peak even at fixed bias.
  Check complex impedance on withheld points. Compare the target crossings with the same mount and source.
  Do not convert an AC table into a transient device.
- **556, heat.** Two distinct harmonics at 2 A and 1 A RMS with 10 and 40 milliohms respectively
  dissipate 40 mW each. A single 50 K/W path gives a 4 K rise. Equal currents at opposite phases
  at the same frequency cancel before the loss calculation. A DC voltage check cannot detect this difference.

Defer automatic vendor fitting, generic class factors, coupled aging and hysteresis models, and a Verilog-A loader.
Require data that can distinguish the proposed effects before adding more parameters.
The limits in Phase BO are proposed acceptance tests. No new simulator, board or hardware result is claimed.
