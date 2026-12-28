<!-- Parallel CLI research run trun_a9856c0370424028800d419d7de99c9e | Processor ultra | 2026-12-27 -->

# MLCC Models for Deterministic Offline PCB Analysis

## Executive Summary

- **Recommendation**: Add a part-specific, charge-based capacitor model to HyperRoute’s existing CPU solver. Use ngspice and OpenVAF as optional offline comparison tools, not as required runtime components. This recommendation needs a measured part and the acceptance tests in this report. [5] [18]
- **Upstream status**: The inspected main-branch commit is `810f289a52cc2905bd07c34743c2011da3937855`, dated **27 December 2026**. The repository has no tags or releases. Its model has an MIT license. [1] [4]
- **Evidence limit**: The repository has four ngspice-oriented plotting examples, not a measured validation suite. No numerical error against a real part is supplied. This report does not claim that any simulator run passed. [8] [3] [9]
- **Main physics gap**: The model has a memoryless DC-bias law and constant series resistance. It does not predict measured hysteresis, aging, temperature, amplitude-dependent loss, or self-heating. Do not present it as a complete MLCC model. [5] [13] [15]
- **Part choice matters**: C0G is comparatively stable. X5R, X7R, and X7S are Class II dielectrics, for which the effective capacitance can change with voltage, temperature, and time. Use curves for the exact part and test conditions. [12] [12] [13]
- **Data rights matter**: The examined Murata S-parameter data are typical small-signal, zero-bias data. Murata restricts their use and prohibits reproduction or redistribution without prior consent. Do not bundle data or fitted derivatives until rights are clear. [29]
- **Determinism is a test requirement**: Pin the solver, compiler, platform, model data, numerical settings, and execution order. A simulator’s ability to load a model does not prove repeatable results. OSDI versions also must match. [30]

**Scope and date.** This report separates observations about the upstream repository from engineering recommendations. The review date is **27 December 2026**. The report uses short, controlled sentences in the style of ASD-STE100. A formal ASD-STE100 compliance audit was not performed. HyperRoute’s existing capabilities and license are the requirements supplied in the question, not independently verified product claims.

## Upstream Repository and Evidence

**The code implements the documented charge equation, but the examples do not establish accuracy for a physical part.** The commit history shows the initial commit on **26 December 2026** and the inspected commit on **27 December 2026**. The latter changes language detection, not the model. At review, the GitHub tag list and release list were empty. These are time-dependent observations. [1] [2]

The complete file tree at the inspected commit has one Verilog-A model, one compiled OSDI file, a Windows compilation script, one SPICE model-definition file, four example decks and four images, plus README, license and Git configuration files. The tree is not truncated. The MIT license, copyright **2026**, requires the copyright and permission notices in copies or substantial portions. The checked-in binary’s platform, compiler version, provenance, and equivalence to the source were not verified. Rebuild it before use. [3] [3] [3] [4]

### Equations and defaults

The model source, initial commit **26 December 2026**, has signal terminals `p1` and `p2` and a ground terminal. It puts the nonlinear capacitor, resistance, and inductance in series. It also has a shunt capacitance to ground at each internal pad and an inductance at each external connection. Its instance defaults are: **`c` = 1 pF**; **`ls`, `rmetal`, `tan_d`, `v0`, `cinf`, `cpad1`, `cpad2`, `lwire1`, and `lwire2` = 0**. The source declares `c > 0` and the other parameters nonnegative. It does not enforce `cinf ≤ c`. Enforcement of the declared ranges depends on the compiler and simulator and was not tested here. [5]

For intrinsic capacitor voltage \(v\), and when \(V_0>0\), the code gives:

\[
Q(v)=C_\infty v+(C_0-C_\infty)V_0\arctan(v/V_0),\qquad
C_{\rm diff}(v)=\frac{dQ}{dv}=C_\infty+\frac{C_0-C_\infty}{1+(v/V_0)^2}.
\]

It uses \(i=dQ/dt\). When `v0 = 0`, it uses \(Q=C_0v\), regardless of `cinf`. Its fixed resistance is \(R_s=R_{metal}+\tan\delta\sqrt{L_s/C_0}\). Thus `tan_d` has no effect when `ls` is zero. The result is **not** a frequency-dependent loss-tangent model. The README, inspected **27 December 2026**, states this limitation. The code does not impose `cinf ≤ c`; a larger value makes differential capacitance increase with bias. That is not the intended decreasing-bias approximation and should be rejected by a product policy that promises that approximation. [5] [7] [7]

The package definitions, **26 December 2026**, are generic, not part-specific. For 0201, 0402, and 0603 inch packages, respectively, they set ESL to **250, 380, and 570 pH**, and each pad capacitance to **24, 54, and 121.5 fF**. Each uses **30 mΩ** metal resistance and **0.07** loss tangent. The wire inductances remain zero. These are examples, not manufacturer limits. Do not add the pad terms again if the existing PCB extraction already includes them. [6] [7]

### Examples, tests, and errors

The three impedance examples, **26 December 2026**, sweep **1 MHz–10 GHz** for seven nominal capacitances in each package. They plot impedance magnitude only. The bias example, same date, makes **501** AC measurements at **1 kHz**, from **0 to 50 V**. It uses the absolute value of the imaginary admittance and includes the model’s pad network. Thus its plotted result is not a direct, sign-sensitive test of intrinsic capacitance. The decks have no numerical assertions, measured reference data, or reported fit errors. The screenshots are not proof of accuracy. There are no Xyce, Spectre, or Qucs-S test decks in the complete tree. [8] [10] [9] [3]

For the example’s intrinsic parameters, the equation gives **0.525 µF** differential capacitance at **9.5 V**, but **0.7961 µF** for \(Q/V\). These are calculated equation checks, not measured validation errors. No upstream RMSE, maximum error, charge-conservation error, passivity error, compiler log, or simulator pass result could be verified. The README says relative OSDI paths depend on the working directory; newer ngspice OSDI documentation, **21 December 2026**, describes netlist-relative paths. Test the pinned build and use controlled absolute paths in automated tests. [9] [7] [11]

## MLCC Physics and Model Boundaries

**A dielectric code is a temperature classification, not a full part model.** The following figures are classification information, not a vendor part table. The TDK automotive specification, dated **24 June 2026**, states the temperature ranges and the stated Class II changes without applied DC voltage. The actual part specification controls. [12] [12]

| Dielectric | Class | Temperature range | Stated temperature behavior |
|---|---:|---:|---|
| C0G | I | −55 to +125 °C | 0 ± 30 ppm/°C |
| X5R | II | −55 to +85 °C | ±15% |
| X7R | II | −55 to +125 °C | ±15% |
| X7S | II | −55 to +125 °C | ±22% |

A Murata measurement guide, **September 2022**, prints −25 °C as the lower X5R limit in one table. That conflicts with the TDK specification and the ROHM application note, **January 2020**, which state −55 °C. Use the exact part specification; do not silently use the conflicting table. [13] [14]

Class II materials can lose substantial effective capacitance under DC bias. The loss depends on the part, thickness, voltage, temperature, and measurement history. C0G usually changes much less. AC amplitude can also change the measured capacitance and loss. For example, Murata’s guide uses a stated test frequency, AC voltage, temperature, and **60-second** DC-bias application. Its AC-amplitude procedure uses **0.01–2 Vrms** and a **30-second** test. These curves are not automatically a near-zero-amplitude differential-capacitance law. Confirm the measurement definition before fitting. [13] [13]

Class II capacitance also changes approximately with the logarithm of time after thermal treatment. Heating above the Curie point can de-age a part; use the actual thermal and voltage history. The KEMET application note, **2008**, gives an X7R example, not a universal aging rate. The upstream equation has no time or history state. A single \(Q(v)\) curve cannot reproduce ferroelectric hysteresis, minor loops, dielectric absorption, or changes with scan rate. [15] [16]

For an ideal series approximation,
\[
Z(j\omega)\approx R_{\rm ESR}+j\omega L_{\rm ESL}+\frac{1}{j\omega C_{\rm diff}},
\qquad f_r\approx\frac{1}{2\pi\sqrt{L_{\rm ESL}C_{\rm diff}}}.
\]
Below resonance, capacitive reactance generally dominates; above it, inductive reactance generally dominates. At resonance the series terms cancel, but the minimum is not always exactly \(R_{\rm ESR}\) when pads, other modes, or frequency-dependent losses matter. Dielectric loss, electrode resistance, ESL and parasitic capacitance can vary with frequency and conditions. A constant resistance derived at one nominal resonance is a narrow approximation. It cannot establish accuracy over the repository’s full 10 GHz sweep. [7] [16]

Ripple current causes loss and heat. For a linear, small-signal model, estimate power from the sum of \(I_{k,\rm rms}^2\operatorname{Re}Z(f_k)\) for the applicable harmonics. Estimate steady temperature rise only with a relevant thermal resistance and mounting condition. A thermal RC needs measured transient thermal data. Nonlinear loss requires large-signal data; do not use the upstream fixed resistance as a thermal guarantee. Murata’s **20 °C** recommendation is tied to its conditions and is not a universal rating. Board copper, airflow, ambient temperature, bias, and current frequency matter. [13] [17]

### Charge, energy, and passivity

**Differential capacitance is \(dQ/dV\), not generally \(Q/V\).** For a measured small-signal \(C_{\rm diff}(v)\), integrate it to obtain charge, with a stated reference charge. Do not use \(Q=C(v)v\) unless the supplied quantity is explicitly the secant capacitance. If a curve includes hysteresis or a large AC stimulus, one static integral is only an approximation. The Würth application note, **2 December 2024**, describes charge-based fitting and measurement-history effects. [16] [16]

For the upstream lossless intrinsic law, a useful energy reference is \(E(0)=0\):

\[
E(v)=\tfrac12 C_\infty v^2+
\tfrac12(C_0-C_\infty)V_0^2\ln\!\left(1+(v/V_0)^2\right).
\]

This follows from \(E=\int_0^v u\,dQ(u)\). For the linear branch use \(E=C_0v^2/2\). Check the sum of the currents at **all three** external terminals. In transient analysis, compare integrated terminal current with the change of charge. Include pad charge, inductor energy, and resistive dissipation in a full-device energy balance. A closed, lossless voltage cycle should return its initial stored energy; a passive lossy cycle must not deliver net energy. A finite set of tests is not a proof of passivity for all signals. A dynamic temperature-dependent model also needs a consistent thermal energy balance. [5] [5]

## Offline Solver and Simulator Options

**A native model is the shortest path to a controlled HyperRoute runtime.** It can use the existing solver’s residual, Jacobian, charge, and time-step interfaces. It still needs independent numerical and physical validation. A formal clean-room process requires an independently written specification, separated implementation and review, and legal review. The source review in this report is not itself such a process.

| Option | Relevant capability | Status for this repository and decision |
|---|---|---|
| Native C++ | No external model compiler or simulator is required at runtime. | Recommended for a small, controlled model. Implement and test it; no HyperRoute implementation was inspected. |
| OpenVAF + OSDI + ngspice | OpenVAF compiles Verilog-A to a shared object. OSDI is an interface; ngspice supplies the solver. ngspice has an OSDI adapter from version 39. | The repository targets this path and supplies decks and a binary. Their execution and correctness were not verified. Use a pinned offline build as a comparison. |
| Xyce | Xyce/ADMS can translate supported Verilog-A into C++ and build a plugin or link it into Xyce. | The repository supplies no Xyce conversion or test. Successful conversion and correct results for this model are unverified. |
| Spectre | Cadence documents native Verilog-A support. | No repository-specific Spectre deck or result was found. It is proprietary and is not a required dependency or acceptance gate. |
| Qucs-S | Qucs-S is a front end. Its documented OSDI path uses the ngspice backend, not QucsatorRF. | No repository-specific Qucs-S test was found. A GUI is not a separate solver validation. |

The primary references are the ngspice 47 manual, **11 August 2026**; Xyce/ADMS guide, **16 November 2022**; Cadence Spectre datasheet, page date **17 December 2026**; and Qucs-S Verilog-A guide, undated, checked **27 December 2026**. None establishes that this particular model passed in all these tools. [18] [19] [20] [21]

Pin both the compiler and the OSDI interface version. The OpenVAF-Reloaded compatibility information, checked **27 December 2026**, lists ngspice 43 with OSDI 0.3, ngspice 44 and later with 0.3/0.4, and ngspice 48 and later with 0.3–0.5. Its text also contains branch-status statements that are not fully consistent; test the exact binaries rather than relying on a branch name. A shared library is native executable code. Do not load an unknown downloaded model into a trusted process. [22] [22]

For a deterministic offline configuration, record the model and data identifiers, solver and compiler versions, operating system and CPU, math library, rounding mode, matrix ordering, thread count, initial conditions, tolerances, frequency grid, time-step method, and any random seed. Disable network access during the run. For the same pinned environment, require byte-identical saved results on repeated runs. For different CPUs or builds, define numerical tolerances instead of promising bitwise identity. Fail visibly on a missing model, data file, convergence failure, NaN, or unsupported feature. Do not silently replace the device with an ideal capacitor.

**License review:** The upstream MIT notice must be retained when applicable. ngspice’s license file, **2026**, lists a modified BSD base and other terms, including MPL 2.0 for its OSDI code. GPL version 3 section 13, **29 June 2007**, permits combinations with AGPL version 3 under specified conditions. Check the exact files, binary distribution, and corresponding-source duties with counsel. Do not assume that every dependency or data set has the repository’s MIT terms. [4] [23] [24]

## Part Fitting and Validation

**Fit the exact part at the intended conditions, then validate with data that were not used for the fit.** A package size and nominal capacitance alone cannot identify a unique model.

1. **Define the part and conditions.** Record manufacturer, part number, revision, dielectric, rated voltage, tolerance, lot, solder and board geometry, temperature, DC bias, AC amplitude and frequency, bias duration, age, thermal history, and measurement direction. Record whether capacitance is series, parallel, differential, or a large-signal measurement. A single curve at one temperature cannot identify the combined effects of temperature, DC bias, and aging.
2. **Fit the charge law.** Use matched low-frequency \(C_{\rm diff}(V)\) data. Fit nonnegative differential capacitance in the declared range, integrate it to get \(Q(V)\), and preserve the measurement reference and uncertainty. Use a monotone constrained interpolation or a compact equation only if it fits the data. Check the reverse sweep and held-out voltages. If the data show hysteresis or amplitude dependence, mark the memoryless fit as limited; do not claim it predicts those effects. Würth reports errors around or below **1%** for selected fits with its own different model and data. That is not an error measurement for the GitHub model. [16] [16]
3. **Measure complex impedance.** Use a calibrated LCR meter, impedance analyzer, or VNA over overlapping bands. Record complex values, port impedance, fixture, test amplitude, DC bias, temperature, and reference planes. Check phase as well as magnitude. Fit C at low frequency, resistance near resonance, and inductance above resonance only where those terms are identifiable. A single resonance cannot uniquely determine broadband dielectric loss, metal loss, and mounting parasitics.
4. **Remove the fixture once.** Apply suitable SOLT or TRL calibration and de-embed the remaining fixture, pads, and vias to the stated component reference plane. Verify open, short, and known standards and check the residual uncertainty. Murata says that calibration and electrical-delay correction can leave land and via effects, which it removes separately. Add HyperRoute’s extracted board parasitics only after the component plane is clear. [25] [26]
5. **Check data and the fitted network.** For real positive, normalized reference impedances, check the maximum singular value of each sampled S matrix against one, within measurement uncertainty. Check reciprocity when applicable. Check fit stability, causality, passivity, and both magnitude and phase over and between measured points. For a transient model, use a stable, passive rational network and an all-frequency passivity check where available. Sampling alone does not prove passivity or causality outside the measured band. Passivity correction can increase fitting error; report the change. [27] [28]
6. **Validate independently.** Use held-out bias points, temperatures, frequencies, parts or lots, and transient waveforms. Report maximum and RMS errors, resonance-frequency error, phase error, repeatability, calibration and de-embedding uncertainty, and the exact valid range. If uncertainty is larger than the proposed fit limit, obtain better data or report the wider uncertainty. Do not extrapolate silently.

The Murata S-parameter terms, page date **22 January 2025**, describe typical high-frequency small-signal data at **20 or 25 °C**, without DC bias. They restrict purpose and prohibit reproduction or redistribution without consent. Ask the rights holder whether fitting, storing, shipping, or sharing derived coefficients is permitted. User-supplied local data is an option only if its terms permit that use. Do not infer large-signal or biased behavior from the zero-bias file. [29]

## Incremental Features and Acceptance Gates

**Build only the functions that improve the existing SPICE and PDN workflow.** The following limits are proposed product gates. They are not upstream test results or guaranteed manufacturer accuracy.

### Recommended features

1. **Part-aware effective capacitance.** Let the user attach a permitted measured or manufacturer curve to a specific component. Evaluate capacitance at the circuit’s DC operating point and declared temperature and age. Show source, conditions, uncertainty, and out-of-range warnings. Do not manufacture a curve from dielectric code or package size.
2. **Charge-consistent transient behavior.** Use one continuous charge function and its derivative for transient and small-signal AC. Give the existing solver a consistent Jacobian. This adds value beyond a static rating check because it changes the predicted circuit response under bias and large voltage changes.
3. **Provenance-aware PDN comparison.** Feed the existing PDN analysis with nominal and biased part models. Show the change in complex impedance, resonance and antiresonance, together with data coverage. Reuse existing parasitic extraction and avoid counting pads, vias, and interconnect twice.
4. **Model qualification.** Store the valid range, test conditions, fit errors, license status, and model version with the result. Permit offline, repeatable import and validation. Do not ship restricted vendor data without permission.

Defer hysteresis, aging prediction, amplitude-dependent loss, and electrothermal feedback until suitable part-specific measurements and validation are available. Without them, show a limitation rather than an invented correction. Do not build a second general SPICE solver, second PCB parasitic extractor, or duplicate PDN viewer. The upstream model and its generic package values do not supply the missing measurements. [7] [16] [29]

### Proposed offline tests

| Test | Procedure and expected result | Reject when |
|---|---|---|
| DC and input validation | Sweep bias from zero to the declared limit and back. With no leakage branch, the settled intrinsic DC current is zero. Check positive finite parameters, terminal KCL, the linear `v0 = 0` case, and values at curve knots. | A parameter is invalid, a value is nonfinite, a branch silently disappears, KCL fails the solver tolerance, or the permitted range is exceeded without a clear error. |
| AC analytic reference | Set **C = 1 µF, L = 1 nH, R = 10 mΩ**, with no pads. The ideal series-model resonance is **5.0329 MHz**; \(|Z|\) is about **159.155 Ω at 1 kHz** and **0.6268 Ω at 100 MHz**. Compare complex impedance, including phase. | Analytic values differ by more than **0.1%**, with a stated absolute floor near zero; the phase sign is wrong; or the resonance grid is too coarse to test the result. |
| Biased AC | For the repository’s example law, use **C₀ = 1 µF, C∞ = 0.05 µF, V₀ = 9.5 V**. At **9.5 V**, the intrinsic differential value is **0.525 µF**. Compare with a small perturbation and the derivative of the transient charge. | The derivative, AC result, and charge function disagree beyond **0.1%** after convergence and pad terms are excluded. Do not compare AC capacitance to \(Q/V\). |
| Transient charge and energy | Apply slow and fast charge/discharge ramps and a closed cycle. Integrate each terminal current; refine the time step and tolerances. Include pad and inductor energy and resistor loss. | Charge or energy residual does not converge toward zero; a lossless cycle creates net energy; or a passive lossy cycle delivers net energy beyond the numerical error budget. |
| PDN | Use the existing extracted board with two capacitors and the same complex measurement plane. Sweep the same frequency grid at zero and intended DC bias. Compare with an independent offline reference and inspect the antiresonance peak. | A pad or via is counted twice, a device is missing, peak location or complex impedance exceeds the predeclared numerical tolerance, or the result is reported outside model coverage. |
| Repeatability and failure | Repeat each test offline with the same pinned environment and inputs. Also remove a data file and force a nonconvergent case. | Identical-environment output changes unexpectedly, a network request occurs, or the run silently substitutes a model or reports success after an error. |

For physical-part acceptance, set limits **before fitting**. An initial proposal is a maximum **5% capacitance error** at held-out bias points, **5% resonance-frequency error**, and **10% complex-impedance magnitude error** in the application band, plus a stated phase limit. Apply these only where measurement uncertainty and data coverage support them. Tighten them if the PDN target requires it. If the part data cannot meet the limits, reject the fit or label it outside its validated use; do not change the limits after seeing the result. The upstream examples supply no measured values against which these gates can presently be applied. [9] [10]

## Synthesis

**Choose the native, charge-based path first, with an optional independent ngspice comparison.** It offers the best control of offline execution and avoids a required external simulator. It also has the largest implementation and test responsibility. OpenVAF and OSDI can reuse the upstream source, but add compiler, binary-interface, platform, and native-plugin controls. Xyce and Qucs-S are useful optional comparisons only after model-specific tests exist. Spectre is not required. [18] [19] [21]

Across **physical accuracy**, **runtime control**, and **data rights**, the limiting factor is not the source code size. It is the lack of verified, part-specific data at the operating conditions. Start with a permitted C–V data set and a measured complex-impedance band. Implement one charge-consistent model. Run the proposed analytic, transient, PDN, repeatability, and held-out physical tests. If the data or rights are missing, keep the existing ideal or generic model and give a clear warning. Do not claim a quantified MLCC prediction. [13] [29] [16]

## References

1. *Commits · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/commits/main/
2. *Configure language detection for Verilog-A files · neurois3/capacitor-mlcc-verilog-a-models@810f289 · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/commit/810f289a52cc2905bd07c34743c2011da3937855
3. *Capacitor Mlcc Verilog A Models*. https://api.github.com/repos/neurois3/capacitor-mlcc-verilog-a-models/git/trees/810f289a52cc2905bd07c34743c2011da3937855?recursive=1
4. *capacitor-mlcc-verilog-a-models/LICENSE at main · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/main/LICENSE
5. *capacitor-mlcc-verilog-a-models/verilog-a/capacitor_mlcc.va at main · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/main/verilog-a/capacitor_mlcc.va
6. *capacitor-mlcc-verilog-a-models/pre_osdi_capacitor_mlcc_models.spice at main · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/main/pre_osdi_capacitor_mlcc_models.spice
7. *GitHub - neurois3/capacitor-mlcc-verilog-a-models: Verilog-A models for multilayer ceramic capacitors (MLCCs). · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models
8. *capacitor-mlcc-verilog-a-models/examples at main · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/tree/main/examples
9. *capacitor-mlcc-verilog-a-models/examples/capacitance_vs_dc_bias.spice at main · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/main/examples/capacitance_vs_dc_bias.spice
10. *capacitor-mlcc-verilog-a-models/examples/z11_vs_freq_0201_0603metric.spice at main · neurois3/capacitor-mlcc-verilog-a-models · GitHub*. https://github.com/neurois3/capacitor-mlcc-verilog-a-models/blob/main/examples/z11_vs_freq_0201_0603metric.spice
11. *ngspice/ngspice/README_OSDI.md*. https://github.com/ngspice/ngspice/blob/master/README_OSDI.md
12. *DELIVERY SPECIFICATION*. https://product.tdk.com/system/files/dam/doc/product/capacitor/ceramic/mlcc/specification/mlccspec_automotive_general_en.pdf
13. *SimSurfing Multilayer Ceramic Capacitors Characteristics Viewer Measurement Conditions*. https://ds.murata.com/simsurfing_data/pdf/en-us/mlcc/sim_mlcc_measuringcond_e.pdf
14. *The Important Points of Multi-layer Ceramic Capacitor Used in Buck Converter circuit*. https://fscdn.rohm.com/en/products/databook/applinote/ic/power/switching_regulator/cera_cap_appli-e.pdf
15. *Multilayer Ceramic Capacitors/axial & radial leaded*. https://content.kemet.com/datasheets/F3101_MIL-PRF-39014.pdf
16. *ANP114 | Voltage and Frequency Dependence of Ferroelectric Class 2 Multilayer Ceramic Capacitors*. https://www.we-online.com/components/media/o753710v410%20ANP114a_Polarization%20DC%20Bias%20MLCC_EN.pdf
17. *Factors Affecting Temperature Rise in MLC Capacitors*. https://www.knowlescapacitors.com/KnowlesCapacitors/media/Resources/MLC/Application%20Notes/an0046.pdf
18. *Ngspice User’s Manual Version 47 (ngspice release version)*. https://ngspice.sourceforge.io/docs/ngspice-47-manual.pdf
19. *Xyce/ADMS Users Guide - Sandia National Laboratories*. https://xyce.sandia.gov/documentation-tutorials/xyce-adms-users-guide
20. *Spectre Simulation Platform Datasheet | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/spectre-simulation-platform-ds.html
21. *Using Verilog-A Models | QUCS-S Documentation*. https://qucs-s-help.readthedocs.io/en/latest/subckts-and-ext-models/using-verilog-a-models.html
22. *GitHub - OpenVAF-Reloaded/OpenVAF: An innovative Verilog-A compiler - reloaded · GitHub*. https://github.com/OpenVAF-Reloaded/OpenVAF
23. *ngspice/ngspice/COPYING*. https://github.com/ngspice/ngspice/blob/master/COPYING
24. *The GNU General Public License v3.0 - GNU Project - Free Software Foundation*. http://www.gnu.org/licenses/gpl-3.0
25. *Multilayer Ceramic Capacitors - S-parameter Measurement Conditions | Multilayer Ceramic Capacitors(MLCC) | Murata Manufacturing Co., Ltd.*. https://www.murata.com/tool/data/sparameterdata/sparameter-mlcc/condition
26. *De-Embedding and Embedding S-Parameter Networks Using a Vector Network Analyzer*. https://www.keysight.com/content/dam/keysight/en/doc/gate/application-notes/5980-2784.pdf
27. *Data Integrity Check and Enforcement - Keysight*. https://helpfiles.keysight.com/csg/N1930xB/Analyzing/Data_Integrity_Check.htm
28. *Best Practices for S-Parameter Extraction to Improve Time-Domain Convergence with Allegro Sigrity Tools Application Note*. https://www.cadence.com/content/dam/cadence-www/global/en_US/documents/tools/ic-package-design-analysis/sigrity-resources/sigrity-powersi-extraction-best-practices-an.pdf
29. *Multilayer Ceramic Capacitors(MLCC) | S-Parameter | Murata Manufacturing Co., Ltd.*. https://www.murata.com/en-us/tool/data/sparameterdata/sparameter-mlcc
30. *GitHub - OpenVAF/OpenVAF-Reloaded: OpenVAF revived by community · GitHub*. https://github.com/OpenVAF/OpenVAF-Reloaded
