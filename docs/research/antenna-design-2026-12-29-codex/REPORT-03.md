# Reproducible Installed-Antenna Verification and Pre-Compliance Architecture

## Executive Summary

- **Use complementary solvers, not a single “antenna score”**: openEMS **v0.37.0** provides time-domain FDTD, PML and near-to-far transformation; Palace **v0.20.0** provides frequency-domain FEM, absorbing boundaries and far-field extraction; NEC2 is useful for thin-wire structures. Choose by geometry and physics, then validate the installed assembly. [1] [3] [15]
- **Do not assume Palace has tagged PML**: its v0.20.0 documentation says PML is not implemented. A later, in-progress development branch adds it, including an antenna example; treat that branch as experimental and pin its commit. [3] [14]
- **Normalize at a declared plane**: Palace 0.20’s driven lumped and wave ports use **1 W incident time-average power** by default—not necessarily 1 W accepted. Earlier releases used different field and power scaling. [2]
- **Convergence and agreement are separate tests**: refine mesh, boundary distance, time or solver tolerance, and angular integration independently; then compare to calibrated measurements. A converged model can still have wrong materials, cable currents or mounting. [34] [9]
- **S11 is not radiation efficiency**: a lossy, poorly radiating antenna can be well matched. Compute accepted power, radiated power, efficiency, gain and realized gain separately; evaluate MIMO correlation using complex embedded fields when losses matter. [8] [16]
- **Use actual benchmarks, but do not claim unperformed tests**: the published Army C-band patch measured **4.583 GHz** resonance, **300 MHz** −10 dB bandwidth and about **8 dBi** gain. Those are comparison targets, not openEMS or Palace results in this report. [9]
- **Installed use can dominate uncertainty**: a public 28 GHz dataset provides measured and simulated 16-port body-phantom patterns, but not the antenna-array design files; its measured files also retain feed-line and connector losses. [10]
- **Pre-compliance is not certification**: harmonic predictions require transmitter spectra and all relevant radiating paths; RF exposure requires the applicable jurisdiction’s procedures. FCC rules permit validated computational SAR in appropriate circumstances, but an ordinary solver run is not automatically an accepted compliance assessment. [19] [26]

**Status and scope.** The versions and rules below were checked against available sources on **29 December 2026**. The procedures and thresholds are a proposed engineering study; no solver, prototype, chamber or certification test was run for this report. Product-specific legal applicability and current standards must be confirmed before release.

## Versioned solver capabilities and model selection

| Capability | openEMS v0.37.0 | Palace v0.20.0 | NEC2, exemplified by nec2c v1.3.2 |
|---|---|---|---|
| Core method | 3D EC-FDTD; broadband pulse followed by Fourier analysis | Primarily driven frequency-domain FEM for this workflow; tetrahedral, high-order fields | Method of moments for segmented conducting wires; some surface patches |
| Open boundary | **Native** Mur and PML, including `PML_8` | **Native** first- or second-order absorbing boundary; **PML unsupported in this tag** | Free-space or supported ground Green functions; no enclosing FDTD/FEM box |
| Radiation | **Native** NF2FF and complex angular fields | **Native** near-to-far surface integration and complex `rE` | **Native** requested `RP` far-field output; inspect the selected output normalization |
| Excitation | Native lumped, microstrip, coaxial and waveguide ports; Python coaxial support is new in 0.37 | Native lumped and numerical modal wave ports | Voltage/current source on wire segments, plus networks and loads; not a general 3D coax wave port |
| Solid dielectrics and complex assemblies | Volumetric materials, including supported dispersive models | Volumetric materials, frequency-dependent permittivity and conductor/impedance boundaries | Standard wire NEC2 is **not a general volumetric dielectric solver**; patches and ground models do not make it one |
| Typical role | PCB radiator, module, cable and nearby dielectric/body | Fine feed geometry, curved package or cross-check at selected frequencies | Whips, dipoles, wire helices and metal-wire approximations |

Sources: openEMS tagged release, feature list, Palace tagged boundaries, Palace release, and NEC2 modeling guide. [1] [35] [3] [2] [15]

**Experimental, not released capability.** Palace’s in-progress changelog describes meshed and extruded 3D PML for frequency-domain driven/eigenmode problems. Its development example uses `"PML": [{"Attributes":[4],"Thickness":1.0,"Layers":4}]` and an interior far-field surface. This is evidence of code and an example, **not** evidence that v0.20.0 supports the option, that it is valid for transient calculations, or that a particular build has been validated. Freeze the development commit, run its tests and compare ABC versus PML before offering it as an experimental backend. [14] [36] [37]

**NEC2 caveats.** Segment connected wires at common endpoints; make source and load segments explicit. The NEC guide suggests segments shorter than roughly **0.1 wavelength**, with **0.05 wavelength or less** near critical regions, while warning against segments much shorter than **0.001 wavelength** and against thin-wire assumptions that fail for thick or closely spaced conductors. Refine within those validity limits rather than blindly doubling segment count. Whip base, ground connection, helix pitch and nearby chassis currents matter; a wire cage is only an approximation of a chassis. [15]

For reproducibility use the v1.3.2 nec2c tag, record its commit and binary hash, and verify the selected loss and ground options. An independent implementation reports a substantial `LD 5` thin/poor-conductor loss discrepancy in **nec2c 1.3.1**; that report alone does not establish whether v1.3.2 fixes it. For loss-sensitive wire work, run an independent regression before trusting either version. [38] [11]

## Offline architecture, excitation and convergence

**Architecture.** Build an offline, versioned pipeline with six separable stages:

1. **Ingest and provenance:** import PCB stackup and copper, package CAD, vendor antenna dimensions, cable and connectors; preserve originals. Assign SI units, coordinate frames, conductor connectivity, dielectric interfaces, operating states and tolerances. Flag opaque packaged antennas whose internal radiator and feed are unknown.
2. **Scene and materials:** construct a tagged electromagnetic scene: geometry revisions, frequency-dependent complex permittivity/permeability, conductivity, surface roughness where justified, sheet or volume treatment, lumped networks and physical temperatures. Give each property a source, uncertainty and valid frequency range.
3. **Solver adapters:** generate native solver inputs and a capability manifest. Reject invalid solver/geometry combinations rather than silently dropping dielectric, loss, body or cable physics. Freeze binaries, dependencies, mesh generator, compiler, commands, environment and hashes; use unique output directories.
4. **Runs:** schedule a baseline plus one-factor-at-a-time and combined convergence cases. Store status, logs, mesh statistics, residuals, energy and simulation-time history, raw complex port data and field dumps. Preserve failed runs.
5. **Independent postprocessor:** convert solver-specific phasors and units to a canonical schema with reference planes, incident-wave convention, full-sphere angular coordinates, complex polarization, port terminations and uncertainty. Save numerical results and plots, not plots alone.
6. **Evidence gate:** report an engineering estimate, uncertainty, comparisons and explicit missing evidence. Produce **pass/warn/refuse** only against a named project criterion; do not emit a legal compliance certificate.

**Ports and reference planes.** A lumped gap port bridges two physically defined conductors across a short feed and is a good first approximation when the gap is electrically small. Test gap size, orientation and mesh. An edge-fed PCB line is better modeled with a microstrip/CPW port on a sufficiently long uniform line, followed by the actual transition and ground return. A coax wave port represents the TEM-like cross-section and can include inner conductor, dielectric and shield; resolve the cross-section and measure mode purity. Preserve external shield geometry if common-mode current is relevant. Palace wave ports are solved as 2D eigenmodes on a one-sided computational boundary; openEMS transmission-line ports place their probes on the mesh and offer `MeasPlaneShift`. [39] [40]

Place the VNA calibration/de-embedding plane and simulated measurement plane at the **same physical cross-section**. Store the line length, propagation constant, loss, impedance, connector and current direction. Validate de-embedding with a known line, open, short and 50 Ω load; do not remove an electrically radiating cable by treating it as a non-radiating two-port. Lumped ports and wave ports with different source impedances are not automatically equivalent. With peak phasors, use \(P_\mathrm{acc}=\tfrac12\operatorname{Re}(VI^*)\); with RMS phasors omit the half. In openEMS, `CalcPort()` exposes `uf_inc`, `uf_ref`, `P_inc`, `P_ref` and `P_acc`; check the port sign and reference impedance. Palace 0.20 uses 1 W incident time-average for its standard driven ports. [8] [2]

**Numerical study.** For every scenario, retain at least a baseline and two refinements. As starting points—not accuracy guarantees—resolve the shortest material wavelength with roughly **20 cells/wavelength** in FDTD, add several cells through substrates and gaps, and use local edge refinement. For FEM vary element size **and polynomial order**, particularly at feed gaps, edges and high-permittivity interfaces. Resolve conductor skin depth volumetrically or use a validated surface impedance when appropriate. Verify passive causal dispersion over the whole band; a single-frequency loss tangent is not a broadband material model. At harmonics, regenerate mesh and material data for the highest analyzed frequency. For FDTD retain the solver’s stability-limited timestep, extend the run until late energy decays, and reject frequency points with weak incident spectrum. A nominal end criterion alone is insufficient for a high-Q structure. [4] [41] [2]

Vary domain size independently of mesh. In openEMS, `PML_8` uses eight boundary cells; its documentation suggests a radiating structure initially at least approximately **λ/4** from PML, followed by a distance/thickness convergence test. In Palace compare outer-sphere radius and first- versus second-order ABC; the second-order condition is not uniformly superior for every field polarization or evanescent field. Vary solver tolerance and verify the achieved linear residual. For either backend repeat the far-field calculation on two valid closed surfaces and compare. [34] [3]

**NF2FF validity.** A closed surface must surround all radiating and scattering objects, lie in a suitable homogeneous exterior, not cut metals or lossy objects, and stay clear of the absorber. A cable crossing the surface creates a real modeling problem: include its relevant radiating length and termination, or use a validated equivalent/exterior formulation—not an unjustified open face. Palace’s documented far-field limitation includes a closed surface, no surface source, and a homogeneous approximately lossless exterior. Converge angular quadrature separately from mesh: use full-sphere weights, refine peaks and nulls, and compare integrated power on successively finer grids. Two principal-plane cuts cannot establish full-sphere directivity or efficiency. [7] [6]

**Verified starter commands.** Obtain and pin the sources and dependencies while online, then transfer the locked source, package cache and inputs to the offline machine. The following commands are examples, not claims of execution:

```bash
# openEMS v0.37.0, with its matching Python/CSXCAD dependencies installed
cd openEMS
MPLBACKEND=Agg python python/Tutorials/Simple_Patch_Antenna.py

# Palace v0.20.0, with Palace, Julia and its example dependencies installed
cd palace/examples/antenna
palace -np 1 antenna_halfwave_dipole.json
julia --project=.. plot_farfield.jl --model halfwave_dipole \
  --file postpro/antenna_halfwave_dipole/farfield-rE.csv

# nec2c v1.3.2, executable installed and working directory at repo root
nec2c -v
nec2c -i Input/MONOPOLE.nec -o monopole.out
```

The tagged openEMS patch writes under the system temporary directory `Simp_Patch`, uses **Mur**, a 50 Ω lumped feed, and two pattern cuts. A PML/full-sphere convergence study requires an explicit modification and new output. The tagged Palace configuration uses 0.0749 GHz, an absorbing sphere and a lumped port; it produces `postpro/antenna_halfwave_dipole/farfield-rE.csv`. Its default `NSample` is 100; the documentation plots use 64,800 and a finer mesh. Notably, the tagged plotting script specifies the `--model`/`--file` syntax above, whereas the rendered tutorial shows different argument syntax; use the script’s interface. The tagged NEC monopole deck requests two angular cuts, not a full-sphere efficiency measurement. [4] [5] [12] [33]

## Derived RF metrics and polarization

**Define the power convention before calculating metrics.** For real, positive \(Z_0=50\,\Omega\), with incident and reflected voltage waves \(V^+,V^-\), define

\[
\Gamma=S_{11}=V^-/V^+,\quad Z_\mathrm{in}=Z_0(1+\Gamma)/(1-\Gamma).
\]

Report \(20\log_{10}|S_{11}|\) in dB and **return loss** \(-20\log_{10}|S_{11}|\) as a positive number. For \(|\Gamma|<1\), \(\mathrm{VSWR}=(1+|\Gamma|)/(1-|\Gamma|)\). Thus −10 dB corresponds to VSWR about **1.92**; VSWR 2 corresponds to approximately **−9.54 dB**. State the threshold, frequency resolution, interpolation and all contiguous bands when reporting bandwidth; fractional bandwidth can be \((f_H-f_L)/[(f_H+f_L)/2]\). These relations presume the stated real reference impedance. Near a denominator singularity or a vanishing incident wave, report invalid rather than a large but misleading value. [4]

For a single matched-reference port, \(P_\mathrm{acc}=P_\mathrm{inc}(1-|S_{11}|^2)\). For an \(N\)-port system driven at port \(i\), with all other ports terminated in their reference impedances, the **net power entering the complete antenna network** is

\[
P_{\mathrm{acc},i}=P_{\mathrm{inc},i}\left(1-\sum_{j=1}^{N}|S_{ji}|^2\right).
\]

Power delivered to other matched loads is not radiated power. Different source/load impedances or simultaneous coherent drives require a power-wave/network calculation; do not apply the single-port expression to them.

For peak complex far fields in free space, define radiation intensity \(U=r^2(|E_\theta|^2+|E_\phi|^2)/(2\eta_0)\), in W/sr, and \(P_\mathrm{rad}=\int_{4\pi}U\,d\Omega\). Then

\[
D=\frac{4\pi U}{P_\mathrm{rad}},\quad
\eta_\mathrm{rad}=\frac{P_\mathrm{rad}}{P_\mathrm{acc}},\quad
G=\frac{4\pi U}{P_\mathrm{acc}}=\eta_\mathrm{rad}D.
\]

For one port and a matched reference source, \(\eta_\mathrm{tot}=P_\mathrm{rad}/P_\mathrm{inc}=(1-|\Gamma|^2)\eta_\mathrm{rad}\), and \(G_\mathrm{realized}=4\pi U/P_\mathrm{inc}=(1-|\Gamma|^2)G\). For an embedded multiport, define the denominator and whether power into other loads counts as an external loss; do not silently call it conductor loss. Describe which dissipations, including body absorption, are inside the system boundary. A 2D plot is a **cut of a 3D-normalized quantity**, not a 2D integral pretending to give total directivity. Use linear watts for integration; convert to dBi afterward. Palace explicitly documents \(rE\) and the peak-phasor factor; openEMS documents complex \(E_\theta,E_\phi\), `Prad` and `Dmax` in its NF2FF output format. Independently verify the angular coverage behind any reported scalar. [6] [7]

**Polarization.** Adopt IEEE spherical coordinates, outward propagation \(+\hat r\), right-handed \((\hat\theta,\hat\phi,\hat r)\), and \(\operatorname{Re}\{\mathbf E e^{+j\omega t}\}\). Then \((E_\theta,E_\phi)=(1,-j)\) is **RHCP** and \((1,+j)\) is **LHCP**. Equivalently, with thumb along propagation, the electric-vector rotation follows the corresponding hand; the apparent clockwise sense reverses when the observer changes viewing direction. openEMS’s circular-component formulas include angle-dependent phase factors, so compare complex fields only after convention conversion. [17] [7]

For \(A=|E_\theta|^2+|E_\phi|^2\) and \(B=\sqrt{(|E_\theta|^2-|E_\phi|^2)^2+4[\operatorname{Re}(E_\theta E_\phi^*)]^2}\), the ellipse axial ratio is

\[
AR=\sqrt{\frac{A+B}{A-B}},\qquad AR_{\rm dB}=20\log_{10}AR.
\]

Perfect circular polarization is **0 dB**; linear polarization tends to infinity. At a field null, or where numerical error makes \(A-B\le0\), mark AR undefined or bounded, not a reliable finite value. State the direction, phasor convention and handedness independently of AR. [42]

**Embedded patterns and ECC.** Solve one port at a time with the other ports terminated as specified. Save phase-coherent complex \(\mathbf F_i(\Omega)=(E_{\theta i},E_{\phi i})\), the excitation normalization and reference plane. For isotropic, unpolarized rich multipath, the envelope-correlation estimate is

\[
\rho_{e,ij}=\frac{|\int_{4\pi}\mathbf F_i\!\cdot\!\mathbf F_j^*\,d\Omega|^2}
{\left(\int_{4\pi}|\mathbf F_i|^2d\Omega\right)
 \left(\int_{4\pi}|\mathbf F_j|^2d\Omega\right)}.
\]

For a different environment replace the identity polarization weighting with a specified angular/polarization covariance and document its normalization. Preserve consistent coordinate bases and phase centers; integrate the full sphere in linear complex units. S-parameter-only ECC is a lossless/high-efficiency approximation and can seriously underestimate correlation for lossy, body-loaded antennas; high isolation alone does not prove diversity performance. An ECC target, such as **<0.5**, is a design heuristic dependent on the propagation model, not a universal legal limit. [16] [43]

## Fixtures, measurement validation and installed effects

**Analytic verification before product modeling.** These fixtures test the pipeline rather than certify a product:

| Fixture | Expected invariant | Suggested test |
|---|---|---|
| Matched 50 Ω load, ideal open and short | \(\Gamma=0,+1,-1\) respectively at the stated plane | Check complex S11, reference-plane shift and phase sign; avoid claiming finite VSWR for \(|\Gamma|=1\) |
| Short electric dipole in free space | \(U\propto\sin^2\theta\), \(D_\max=1.5\) or **1.76 dBi** | Integrate the sphere, verify rotational symmetry and nulls |
| Thin half-wave dipole | \(|E_\theta|\propto|\cos[(\pi/2)\cos\theta]/\sin\theta|\), \(D_\max\approx1.64\) or **2.15 dBi** | Compare openEMS, Palace and NEC with equivalent length, radius, feed and normalization; finite radius/gap cause deviations |
| PEC quarter-wave monopole over infinite PEC ground | Upper-hemisphere field is the image-equivalent half-wave dipole; ideal directivity approximately **5.15 dBi** | Compare only the upper hemisphere and use an infinite-ground model, not a finite PCB plane |
| Synthetic Jones fields | \((1,-j)\): RHCP, AR 0 dB; \((1,0)\): linear, AR infinite | Repeat after coordinate rotations and phasor-convention conversion |
| Two synthetic embedded fields | Identical patterns give ECC 1; orthogonal fields with the stipulated weighting give 0 | Test sphere weights, phase and polarization; reject zero-norm fields |

The Palace antenna example supplies the half-wave formula and a finite-radius reference geometry; its arms are **1 m**, radius **0.05 m**, gap **0.01 m**, surrounded by a **6 m** sphere at **74.9 MHz**. It is an approximate comparison to the infinitely thin analytical result, not an exact impedance standard. [5]

**Measured PCB benchmark.** The 2006 Army Research Laboratory study provides an aperture-coupled patch: **680 × 860 mil** patch, **4 × 4 inch** ground/substrates, **50 × 430 mil** slot, 125- and 20-mil substrates, a 55-mil feed, and approximately \(\epsilon_r=2.33\). Its prototype measured resonance around **4.583 GHz**, −10 dB bandwidth **300 MHz**, and gain near resonance about **8 dBi**. The study’s two commercial simulations disagreed: one predicted about **4.49 GHz** and **5.3 dBi**, illustrating why a plausible S11 plot is not enough. Reconstruct the connector, bonding layer and finite ground as far as the publication allows, then compare resonance, complex S11 where available, gain and pattern cuts. The paper does not provide a complete machine-readable uncertainty and geometry package; treat its plots and approximate numbers as a published benchmark, not an exact golden file. [9] [9]

**Installed and body benchmark.** The Aalto 28 GHz dataset has free-space and phantom measurements and simulations for **16 ports**, complex polarimetric 3D patterns, and body-phantom meshes. Simulation is sampled at 1° in both angles; the measured phantom data use 1° theta and 10° phi. The antenna-array design itself is not in the dataset, and measured feed/connector losses were not de-embedded. Use it first to test import, coordinate conversion, resampling, pattern integration and repeatability; do not claim an independent solver reproduction without the missing design and measurement details. [10]

**Measurement protocol.** At each band edge and representative channel, perform a calibrated VNA sweep at the intended port plane with the actual matching network and controlled cable route. Record connector torque, cable bends, calibration standards, temperature and repeat connections; measure S-parameters with other ports terminated. Use a calibrated reference antenna and chamber, both polarizations, known coordinate alignment, full-sphere sampling, and complex phase when required. Measure the same enclosure, battery state, LCD on/off and cable routing as the model. A current clamp or near-field probe can identify a radiating cable, but adding a probe, ferrite or balun changes the system and must be modeled or controlled. Repeat unloaded and loaded configurations and retain raw Touchstone files, polarimetric patterns and calibration records. The Army study used a standard-gain-horn substitution and reported positioning repeatability of roughly **±0.25 dB**, not a complete uncertainty budget. [9]

**Installed model and uncertainty.** Include actual plastic thickness, \(\epsilon_r(f)\) and loss; metal shields, seams, screws and ground bonds; battery can and tabs; LCD layers, flex, frame and state-dependent electronics; cable shield and connector, including common-mode termination. Represent head and hand with explicitly positioned lossy phantoms and plausible separations, then compare free-space, head-only, hand-only and combined cases. Material and posture uncertainty can dominate mesh error. IT’IS Tissue DB provides downloadable, versioned properties; its dielectric database notes that some tissues are assigned values from similar tissue, so do not equate a database lookup with a measured phantom. [31] [32]

**Proposed acceptance gates—not standards.** For two successive refinements, initially require complex \(|\Delta S_{11}|<0.02\) over the useful band, resonance movement <1%, accepted/radiated-power change <0.2 dB, peak gain change <0.5 dB, and efficiency change <2 percentage points; tighten where project margin demands. Test domain and angular refinement independently. For experiment/model comparison, set pre-agreed targets such as resonance within 2%, peak gain within 1 dB and significant-lobe pointing within 5°, **only if the combined measurement and model uncertainty supports them**. Treat pattern null depth, small cross-polar signals and narrow resonances with absolute error or noise-floor bounds rather than unstable dB differences.

Maintain an error budget for mesh/time/ABC/angle, CAD tolerances, materials, feed/de-embedding, mounting, calibration, cable repeatability and chamber. Combine genuinely independent random standard uncertainties by root-sum-square; retain correlated terms and bounded model biases separately, then report a justified coverage factor or conservative interval. Do not infer confidence from mesh convergence alone.

**Negative tests and refusal.** Deliberately reverse a port, shift the reference plane, use an insufficient time window, remove a radiating cable, alter phantom spacing, coarsen the angular grid, interrupt the NF2FF surface and supply a zero source spectrum. Each should trigger a failure, warning or explainable change. Check passive power balance and reciprocity where applicable; flag efficiencies above one beyond uncertainty. Refuse full-sphere gain/ECC when only cuts or uncalibrated magnitudes exist; refuse installed predictions when opaque package, cable or material uncertainty is outcome-determining; refuse SAR/compliance conclusions without the required validated process.

## Emissions, exposure and market access

**Harmonic and spurious screening.** A linear full-wave antenna solve does **not** create harmonics from a fundamental. Obtain the transmitter’s measured or justified source spectrum at each harmonic and spurious frequency, including power or complex source waves, impedance, bandwidth, detector, modulation, duty cycle and operating state. Characterize loading and the matching/filter network at those frequencies. Re-solve the installed structure at each frequency with valid dispersion, mesh and boundary; multiple coherent sources require amplitudes and phases. Other paths—clocks, switching supplies, PCB seams and cables—need their own source models or radiated measurements. If source spectra, impedances or alternate radiators are unknown, output **risk unknown**, not “passes.”

For a single 50 Ω-reference antenna port, \(\mathrm{EIRP}(\Omega)=P_\mathrm{inc}G_\mathrm{realized}(\Omega)\), in linear units. Equivalently, use accepted power times gain; do not apply mismatch loss twice. In dB, use the corresponding dBm plus dBi, with cable loss and reference plane explicitly accounted for. Peak directional EIRP and integrated TRP are different. These calculations are screening estimates unless the prescribed detector, bandwidth, maximization and test configuration are also met.

| Jurisdiction and example | What the cited source says | Practical constraint |
|---|---|---|
| **United States**, FCC Part 15 digital modulation in specified bands | 47 CFR §15.247 sets mode-specific conducted power and unwanted-emission rules. Its general 6 dBi antenna-gain baseline has stated fixed point-to-point and other exceptions; outside-band attenuation may be 20 or 30 dB under specified measurement conditions, with restricted-band limits also relevant. | Do not treat **6 dBi** as a universal antenna cap or apply §15.247 to every radio. Under §15.33, an intentional radiator below 10 GHz is generally investigated to its tenth harmonic or 40 GHz, whichever is lower, subject to the rule’s details. |
| **EU/EEA**, radio equipment | RED 2014/53/EU, Articles 3, 17 and 18, concerns health/safety, EMC, spectrum use and conformity assessment/declaration. ETSI EN 300 328 V2.2.2 specifies **20 dBm mean EIRP during a burst** for its covered 2.4 GHz wideband equipment, with further conditions. | This is an example standard and scope, not a limit for every EU transmitter. Check the Commission’s harmonised-standards list and transition dates at placement on the market. A listed standard provides presumption of conformity only for requirements it covers; Article 17 can require notified-body involvement when applicable harmonised standards are not fully used. |
| **Canada**, specified licence-exempt devices | RSS-Gen Issue 6 and RSS-247, Issue 4 with October 2026 amendment, cover their stated equipment and bands. RSS-247 §6.6 specifies 20/30 dB conditions and references restricted-band requirements. | Verify the applicable RSS, edition, transitional provisions, actual antenna list and RF exposure requirements; do not import FCC exceptions without checking Canadian text. |

Regulatory details: FCC §15.247, FCC §15.33, RED consolidated text and ISED RSS-247. [18] [19] [20] [21] [22]

**Module and host integration.** An existing module approval is conditional, not a blanket approval of every host. In the US, §15.204(c) addresses same-type antennas of equal or lower directional gain and changes; antenna type concerns similar in-band **and out-of-band patterns**. The FCC module guide 996369 D01 v04r02 stresses the certified antenna list and a permissive-change process for a different type. Follow the actual grant and integration instructions, including trace dimensions, placement, exposure and any DFS-specific restrictions; do not infer permission solely from a lower gain. For Canada, RSS-Gen requires antenna-type, maximum-gain and impedance information and a rationale for worst-case testing; RSP-100 addresses host/module conditions. [23] [24] [25]

**SAR pre-screening.** In a tissue region use \(\mathrm{SAR}=\sigma_\mathrm{eff}|E_\mathrm{peak}|^2/(2\rho)\), or \(\sigma_\mathrm{eff}|E_\mathrm{rms}|^2/\rho\), with conductivity, mass density, drive scaling and averaging clearly defined; avoid double-counting dielectric loss. Map local values and perform a validated mass-averaging algorithm only with adequate mesh, tissue properties and exposure geometry. openEMS 0.37 reports a SAR averaging implementation, but its optional `--autorange` does **not guarantee finding the global peak**; disable or independently bound that shortcut for a serious screen. [1]

For context, FCC §1.1310 gives an uncontrolled-population localized head/body limit of **1.6 W/kg averaged over 1 g**, subject to its frequency and body-region rules; ISED RSS-102 also specifies **1.6 W/kg over 1 g** for head, neck and trunk and different limb limits and averaging time. These are not interchangeable with every EU or other exposure criterion. ISED’s SAR measurement procedure references IEC/IEEE 62209-1528 with national deviations; above 6 GHz, the relevant exposure metric may be power density rather than SAR. FCC and ISED both allow appropriately validated numerical assessments under specified procedures, so a laboratory measurement is not categorically the only legal route. The ordinary workflow proposed here is **pre-screening only**. [26] [27] [28]

**OTA and laboratory handoff.** For TRP, operate the finished radio at its specified power and integrate calibrated, polarization-resolved EIRP over the sphere: \(\mathrm{TRP}=(1/4\pi)\int \mathrm{EIRP}(\Omega)d\Omega\). For TIS, use a communication tester to find the incident level meeting the applicable receiver error-rate criterion at each direction/polarization, then apply the relevant standard’s sensitivity integration—not an arithmetic average of dBm. Include receiver self-noise and desense, which a passive antenna simulation cannot predict. Test required channels, modes, battery/thermal states and free-space and applicable hand/head positions. CTIA’s test-scope example, v8.0.2, distinguishes TRP and TIS and names applicable phantom configurations; use the edition required by the customer or certification program, not an assumed universal edition. [29] [44] [30]

Engage a suitably equipped, and where required accredited or recognized, laboratory for prescribed radiated emissions, receiver/OTA performance, exposure or authorization evidence that the team cannot produce under accepted procedures. A lab is especially important near limits, for unknown radiators, body-worn use, changes outside a module grant, or when standards require calibrated facilities. The manufacturer or responsible party still owns the final applicability assessment, documentation and product configuration.

## Synthesis

**Recommended release sequence:** first prove numerical correctness on analytic fixtures; then demonstrate cross-solver agreement for shared, physically equivalent cases; next measure the installed product in repeatable free-space and loaded configurations; finally route emissions, exposure and market-access questions to the applicable authorized assessment. Track numerical uncertainty, physical-model uncertainty and regulatory evidence as **three separate dimensions**.

| Decision | Appropriate evidence | Action |
|---|---|---|
| **Engineering estimate** | Valid geometry/ports and converged model, with stated uncertainties | Use to compare design variants; label assumptions and solver/version. |
| **Validated installed prediction** | Above plus calibrated complex S-parameters and radiated comparisons for representative states | Use within the tested bands, geometries and uncertainty envelope; revalidate material, cable or enclosure changes. |
| **Pre-compliance risk** | Source spectra, all relevant paths, applicable test settings and margin | Screen worst cases; escalate insufficient margin or missing data. |
| **Authorization/conformity** | Applicable jurisdiction-specific assessment, documentation and accepted test or validated computational evidence | Use the responsible certification/declaration route; never substitute a simulation plot for it. |

Select **openEMS** for broadband volumetric exploration, **Palace** for locally refined frequency-domain cross-checks, and **NEC2** for thin-wire studies only within its modeling assumptions. Use experimental Palace PML only behind a separately qualified feature flag. If accepted power, a closed exterior, materials, source spectra or calibrated measurements cannot be established, preserve the result as an explicitly limited estimate—or refuse the corresponding claim. [45] [3] [15] [26]

## References

1. *Release v0.37.0 · thliebig/openEMS*. https://github.com/thliebig/openEMS/releases/tag/v0.37.0
2. *Release v0.20.0 · awslabs/palace*. https://github.com/awslabs/palace/releases/tag/v0.20.0
3. *palace/docs/src/guide/boundaries.md at v0.20.0 · awslabs/palace · GitHub*. https://github.com/awslabs/palace/blob/v0.20.0/docs/src/guide/boundaries.md
4. *openEMS/python/Tutorials/Simple_Patch_Antenna.py at v0.37.0 · thliebig/openEMS · GitHub*. https://github.com/thliebig/openEMS/blob/v0.37.0/python/Tutorials/Simple_Patch_Antenna.py
5. *Dipole Antenna and Radiation Fields · Palace*. https://awslabs.github.io/palace/stable/examples/antenna
6. *palace/docs/src/features/farfield.md at v0.20.0 · awslabs/palace · GitHub*. https://github.com/awslabs/palace/blob/v0.20.0/docs/src/features/farfield.md
7. *Near-Field to Far-Field Transformation (NF2FF) *. https://docs.openems.de/en/stable/concepts/nf2ff.html
8. *Ports *. https://docs.openems.de/en/stable/concepts/ports.html
9. *HFSS Simulation Data*. https://www.govinfo.gov/content/pkg/GOVPUB-D101-PURL-LPS125453/pdf/GOVPUB-D101-PURL-LPS125453.pdf
10. *Numerical and experimental body phantoms for simulating and measuring radiation patterns of a mobile phone at 28 GHz - Aalto University's research portal*. https://research.aalto.fi/en/datasets/numerical-and-experimental-body-phantoms-for-simulating-and-measu
11. *nec2-rs/docs/nec2c-deviations.md at main · CyberDev-space/nec2-rs · GitHub*. https://github.com/CyberDev-space/nec2-rs/blob/main/docs/nec2c-deviations.md
12. *palace/examples/antenna/plot_farfield.jl at v0.20.0 · awslabs/palace · GitHub*. https://github.com/awslabs/palace/blob/v0.20.0/examples/antenna/plot_farfield.jl
13. *nec2c/README at v1.3.2 · KJ7LNW/nec2c · GitHub*. https://github.com/KJ7LNW/nec2c/blob/v1.3.2/README
14. *palace/CHANGELOG.md at main · awslabs/palace · GitHub*. https://github.com/awslabs/palace/blob/main/CHANGELOG.md
15. *Section II - Structure Modeling Guidelines - NEC2*. https://www.nec2.org/part_3/secii.html
16. *On S-Parameter based Complex Correlation of Multi- Port Antenna*. https://publications.lib.chalmers.se/records/fulltext/227722/local_227722.pdf
17. *Polarized Fields - MATLAB & Simulink*. https://www.mathworks.com/help/phased/ug/polarized-fields.html
18. *47 CFR § 15.247 Operation within the bands 902-928 MHz, 2400-2483.5 MHz, and 5725-5850 MHz.*. https://www.ecfr.gov/current/title-47/section-15.247
19. *eCFR :: 47 CFR 15.33 -- Frequency range of radiated measurements.*. https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-A/section-15.33
20. *EUR-Lex - 02014L0053-20260530 - EN - EUR-Lex*. https://eur-lex.europa.eu/eli/dir/2014/53/2026-05-30/eng
21. *EN 300 328 - V2.2.2 - Wideband transmission systems; Data transmission equipment operating in the 2,4 GHz band; Harmonised Standard for access to radio spectrum*. https://www.etsi.org/deliver/etsi_en/300300_300399/300328/02.02.02_60/en_300328v020202p.pdf
22. *RSS-247 — Digital Transmission Systems, Frequency Hopping Systems and Licence-Exempt Local Area Network Devices in 902-928 MHz, 2400-2483.5 MHz, 5150-5350 MHz, and 5470-5895 MHz bands*. https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-247-digital-transmission-systems-dtss-frequency-hopping-systems-fhss-and-licence-exempt-local?wbdisable=true
23. *eCFR :: 47 CFR 15.204 -- External radio frequency power amplifiers and antenna modifications.*. https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.204
24. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?desc=996369%20D01%20Module%20Certification%20Guide%20v04r02&id=PobVU%2B%2FX6V85SizKqImfeA%3D%3D&tracking_number=44637
25. *RSS-Gen — General Requirements for Compliance of Radio Apparatus*. https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-gen-general-requirements-compliance-radio-apparatus?initialSessionID=130-5914249-2830364&ld=ASXXSCTCADirect
26. *47 CFR § 1.1310 Radiofrequency radiation exposure limits.*. https://www.ecfr.gov/current/title-47/section-1.1310
27. *RSS-102 — Radio Frequency (RF) Exposure Compliance of Radiocommunication Apparatus (All Frequency Bands)*. https://www.ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-102-radio-frequency-rf-exposure-compliance-radiocommunication-apparatus-all-frequency-bands?wbdisable=true
28. *RSS-102.SAR.MEAS — Measurement Procedure for Assessing Specific Absorption Rate (SAR) Compliance in Accordance with RSS-102*. https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/measurement-procedure-assessing-specific-absorption-rate-sar-compliance-accordance-rss-102
29. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2021/02/CTIA-01.01-Test-Scope-Requirements-Applicability-V8_0_2.pdf
30. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2026/03/CTIA-01.90-Informative-Reference-Material-V9.0.0.pdf
31. *DOWNLOADS » IT'IS Foundation*. https://itis.swiss/virtual-population/tissue-properties/downloads
32. *Dielectric Properties » IT'IS Foundation*. https://itis.swiss/virtual-population/tissue-properties/database/dielectric-properties
33. *nec2c/Input/MONOPOLE.nec at v1.3.2 · KJ7LNW/nec2c · GitHub*. https://github.com/KJ7LNW/nec2c/blob/v1.3.2/Input/MONOPOLE.nec
34. *Boundary Conditions *. https://docs.openems.de/en/stable/concepts/bc.html
35. *GitHub - thliebig/openEMS: openEMS is a free and open-source electromagnetic field solver using the EC-FDTD method. · GitHub*. https://github.com/thliebig/openEMS
36. *awslabs/palace/examples/antenna/antenna_halfwave_dipole_pml.json*. https://github.com/awslabs/palace/blob/main/examples/antenna/antenna_halfwave_dipole_pml.json
37. *palace/docs/src/guide/boundaries.md at main · awslabs/palace*. https://github.com/awslabs/palace/blob/main/docs/src/guide/boundaries.md
38. *GitHub - KJ7LNW/nec2c at v1.3.2 · GitHub*. https://github.com/KJ7LNW/nec2c/tree/v1.3.2
39. *Ports — openEMS 0.37.0 documentation*. https://docs.openems.de/en/latest/concepts/ports.html
40. *Boundary Conditions · Palace*. https://awslabs.github.io/palace/stable/guide/boundaries
41. *Simulation — openEMS 0.37.0 documentation*. https://docs.openems.de/en/latest/concepts/simulation.html
42. *ECE 604, Lecture 18*. https://engineering.purdue.edu/wcchew/ece604f18/latex%20lecture%20notes/LectureNotes18.pdf
43. *Correlation in MIMO Antennas*. https://www.mdpi.com/2079-9292/9/4/651
44. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2021/02/CTIA-01.50-Wireless-Technology-3GPP-Radio-Access-Technologies-V6_0_3.pdf
45. *Introduction — openEMS 0.37.0 documentation*. https://docs.openems.de/en/stable/intro.html
