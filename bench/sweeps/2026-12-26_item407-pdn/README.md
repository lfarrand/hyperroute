# Item 407. Plane modes and a load pulse

The [test board and plan](../../../tests/fixtures/pdn_cavity/) specify all the inputs for this numerical comparison.
The board represents ideal component ports. The test does not use a physical board or a measurement on hardware.
The two 35 µm copper sheets have a 120 mm by 75 mm common area. The 1.53 mm core has Dk 4 and Df 0.015.
The pulse rises to 2 A in 10 ns. It stays at 2 A for 50 ns. The fall takes 10 ns.

## Plane frequencies

For the rectangle, the independent calculation uses
`299792458 / (2 sqrt(Dk)) * hypot(m / width, n / height)` with lengths in meters.
The four modes through 1.5 GHz are 624.568, 999.308, 1178.432 and 1249.135 MHz.
The frequency comparison uses the unloaded modes. The loaded peaks can differ from these frequencies.

For the second case, remove a 30 mm square from the center of the supply plane.
The HyperRoute mesh has 16 by 10 cells before the cutout. Each cell has a 7.5 mm side.
The cutout removes 16 cells. The [Meep reference](reference.py) uses a separate time domain field solution.
It uses the dual problem in two dimensions.
The axial magnetic field at an electric wall has the same zero normal derivative as the axial electric field at a magnetic wall.
The perimeter and the aperture have this boundary condition. The reference ignores losses for the mode frequencies.

[Meep 1.36.0](https://github.com/NanoComp/meep) ran at 12 and 24 cells per 15 mm.
[The raw output](meep.txt) gives normalized frequency, frequency in Hz, Q, fit error and amplitude.
Use only the frequencies. The lossless fit does not measure Q.
The fifth mode straddles 1.5 GHz between the two resolutions. The cutout sweep extends to 1.55 GHz to include it.

| Mode | HyperRoute (MHz) | Meep at 24 cells (MHz) | Absolute relative error |
| --- | ---: | ---: | ---: |
| 1 | 505.263 | 512.678 | 1.446% |
| 2 | 832.522 | 845.771 | 1.567% |
| 3 | 1153.649 | 1157.559 | 0.338% |
| 4 | 1269.263 | 1291.591 | 1.729% |
| 5 | 1482.441 | 1500.503 | 1.204% |

## Transient checks from the first review

The first trial used a 0.2 mm core. PEX omitted the long supply branch in this geometry.
The [SPICE matrix](thin-pex.cir) was [singular](thin-report.json). The audit now checks the DC path before simulation.
The 1.53 mm core gives a complete network with C1 near, far and absent.

The backward Euler trial gave 0.311949 V of droop. Its [direct deck](initial.cir) gave [0.491984 V](initial-ngspice.txt).
The first trapezoidal trial gave 0.493898 V. The [direct deck](direct.cir) gave [0.489429 V](ngspice.txt).
**Do not use the 0.913% difference as evidence of accuracy.** Both results changed with the step.

The [old native results](prior-native.txt) use the [same circuit](../../../tests/fixtures/pdn_cavity/near.cir) from the 1.5 GHz extraction.
The number in each file name is the initial number of intervals.
At 370 ns the last two voltages were 3.468775 V and 3.458770 V for 71040 intervals.
The upper limit was 3.465 V. The old report gave 300 ns to settle after release.
The extension to 450 ns found 130 more samples outside the limits.

The [old CLI results](prior-cli.txt) include a second effect.
The AC upper limit changed the PEX sections as well as the integration step.
For example, R2 changed from 66.67 µΩ at 1500 MHz to 58.34 µΩ at 1875 MHz.
Do not compare these circuits to measure the integration error.

## Fixed circuit and time step

The [state equations](state_space.py) use a separate series RL branch for each inductor and one voltage for each capacitor.
A matrix exponential advances the state across each linear part of the pulse.
The [results](state-space.txt) show a mode at 19.657 GHz in the 1.5 GHz extraction.
The sharp changes of slope excite this mode. Small phase errors change the sum of the oscillations after the pulse edges.
A small matrix residual at each step does not bound this error.

The new solver uses the item 404 matrix and the DC solution.
It splits the pulse at each change of slope. It uses eight matrix squares to combine 256 trapezoidal substeps per sample interval.
It halves each sample interval and compares voltages at common times and both extrema.
Two successive comparisons must agree within 0.25% of the larger excursion plus 1 nV.
The final midpoint difference from linear interpolation must also stay within 0.5% plus 1 nV.
If a limit stops the calculation before convergence, the audit gives no margins.

The [new native results](refined-native.txt) give the file name, droop and positive excursion in volts, maximum sample interval in seconds,
maximum refinement difference in volts, time to settle in seconds (−1 for unconfirmed) and reason.

| Initial intervals | Old droop (V) | New droop (V) |
| ---: | ---: | ---: |
| 35520 | 0.493196 | 0.709251 |
| 53280 | 0.526601 | 0.709259 |
| 71040 | 0.493898 | 0.709256 |
| 88800 | 0.725920 | 0.709232 |
| 96200 | 0.495023 | 0.709258 |
| Extension to 450 ns | 0.493898 | 0.709230 |

The [ngspice 42 measurements](ngspice-refinement.txt) include both original steps and each control in [the reference script](refine.py).
At 0.5 ps and 0.25 ps the original settings gave 0.489377 V and 0.669862 V of droop.
Gear with maximum order 6 did not converge in the trial from 1 ps to 0.125 ps.
The table gives the trapezoidal results with maximum order 2, `reltol=1e-6` and `trtol=1`.
The output step and maximum internal step have the same value.

| Maximum step (ps) | Fixed 1.5 GHz circuit, droop (V) | Default 1 GHz circuit, droop (V) |
| ---: | ---: | ---: |
| 0.25 | 0.669912 | 0.682713 |
| 0.125 | 0.702193 | 0.692983 |
| 0.0625 | 0.707670 | 0.693351 |
| 0.03125 | 0.708874 | 0.693308 |
| 0.015625 | 0.709164 | 0.693289 |

The three finest steps must agree within 1% for each excursion.
On the fixed 1.5 GHz circuit the largest droop difference from the finest reference is below 0.02%.
This checks time integration on each fixed network. The two networks give different results.
The comparison does not establish mesh convergence or physical accuracy.

## CLI and observation interval

The pulse now uses the larger of the PEX default (1 GHz) and the reciprocal of rise time.
The default prevents a coarser mesh for slow pulses. The reciprocal sets a minimum frequency for faster edges.
This rule does not bound the harmonics of an ideal ramp.
The [default circuit](default.inc) uses the same components and pulse through release as the new audit.
Its 740 ns period and the audit period both exceed the 670 ns observation window.

The new observation interval after release is twice the original 300 ns.
The second 300 ns must stay within limits. This interval covers the full first observation period again to check for later excursions.
The two finest grids must agree on the return time to within two sample intervals.
A [regression test](../../../tests/test_pdn_cavity.cpp) also puts the first return at the final sample of an RC response.

At 31.25 fs the extended ngspice run gave a 2.606692 V minimum and a 3.927411 V maximum.
A change of `reltol` from 1e−6 to 1e−8 gave the same extrema to six decimal places.
The check permits a 0.5% difference at each of the two finest steps.
From 370 ns to 670 ns the tighter run gave 2.885825 V to 3.748326 V.
The model cannot confirm a time to settle in this window.

The audit gave 0.693279 V of droop and 0.627744 V of positive excursion.
The differences from the 31.25 fs reference were 0.0041% and 0.0531%.
The [CLI checks](checks.txt) gave the same step object at 1000, 1250, 1500, 1750, 1875 and 2000 MHz.
The AC sweep ended at each specified frequency.

| C1 distance to U1.1 | Droop (V) | Lower margin (V) | Upper margin (V) |
| --- | ---: | ---: | ---: |
| 2 mm | 0.693279 | −0.528279 | −0.462744 |
| 32 mm | 0.914020 | −0.749020 | −1.067020 |
| No C1 | 4.127241 | −3.962241 | −4.482419 |

All three results give a null time to settle and the reason for the unconfirmed result.
The ideal load has no voltage clamp. It permits a negative voltage without C1.
Use these numbers to compare the circuits. They do not predict an IC response below the supply limit.
The cutout case requests only AC. Its step status is `unassessed`.

## Reproduction

Use the files in this checkout and KiCad 10.0.9. Run the commands in this directory.
Use a Python environment with Meep 1.36.0, NumPy and SciPy for the field and state calculations.
Supply the paths to ngspice 42 and HyperRoute.

```sh
OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 python3 reference.py > meep.txt
OPENBLAS_NUM_THREADS=1 python3 state_space.py > state-space.txt
python3 refine.py /path/to/ngspice > ngspice-refinement.txt
python3 verify.py /path/to/hyperroute > checks.txt
```

The reference script keeps the raw extrema, their times and sample counts.
The verification script checks the reference limits and compares both complete report files across two runs per case.
It checks the input board after each run. It saves each `pdn_cavity` object as compressed JSON.
The full audit JSON includes build provenance. Compare its hash within one build.
Run the `[item407]` tests for the five fixed-deck intervals, the extension and the RC test.
