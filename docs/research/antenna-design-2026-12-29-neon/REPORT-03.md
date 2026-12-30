# Offline Antenna Simulation and RF Pre-Compliance Study

## Executive Summary

- **Choose by physics, not fashion:** openEMS is a practical broadband FDTD baseline; Palace is attractive for conformal, frequency-domain modeling; NEC-2 is efficient for thin wires. Extremely small NFC coils may be better served initially by a quasistatic extractor, not an enormous radiation box. [66] [9] [12]
- **Version-specific boundary caveat:** The Palace **v0.20.0** boundary guide says its electromagnetic PML is not implemented, although other Palace material mentions PML. Use and converge its documented absorbing boundaries unless a pinned build has independently verified PML support. [65] [65]
- **Convergence is a release gate:** Start with **15–20 cells per shortest material wavelength**, refine electrically important gaps and edges, and check the actual neighboring-cell ratios. Convergence in resonance, complex S11, power balance and radiation pattern matters more than the initial mesh rule. [1]
- **Radiation is not matching:** IEEE gain uses **accepted** power; realized gain also includes port mismatch. A good S11 does not demonstrate high efficiency, adequate gain or regulatory compliance. [24] [24]
- **Model the product, not just its radiator:** Plastic, finite grounds, batteries, metal and cables can change both impedance and radiation. A published 2.4 GHz plastic-case example shifted resonance by **100–200 MHz**; a particular wearable's hand phantom approximately halved its radiation efficiency. Neither is a universal correction factor. [34] [35]
- **Use SAR simulations as screening:** The openEMS v0.37 documentation says its spatial averaging methods have **not been validated** against IEC/IEEE 62704-1, despite one method's name. Its calculated SAR is not a compliance determination. [42]
- **Rules differ materially:** For example, FCC §15.247's **1 W** conducted limit applies to specified digital-modulation systems with antenna-gain and other conditions; EU EN 300 328 gives a **20 dBm EIRP** limit for the specified 2.4 GHz equipment. They are not interchangeable limits. [48] [51]
- **A module grant is conditional:** A lower-gain antenna is not automatically authorized. For host PCB trace designs, FCC guidance requires the approved reference design and its boundary conditions; the grantee and certification body must assess changes and host exposure. [57]
- **No device was simulated for this study:** Numerical examples below are calculations, published benchmarks or proposed acceptance gates—not measured performance of an unspecified PCB, nor a legal certification opinion.

## Offline full-wave solver architecture and convergence

### Selection and PCB workflow

| Architecture | Strongest use | Main costs and limits |
|---|---|---|
| **openEMS v0.37 FDTD** | One transient produces a broadband response; PCB antennas, dispersive materials, time-domain pulses and near-field interactions. | Rectilinear staircasing; the smallest gap or layer can set a very small global timestep; air and housing consume volume. |
| **AWS Palace v0.20 FEM** | Curved connectors, enclosures, antipads and locally refined 3D dielectric geometries; a few frequencies or narrow resonances. | Tetrahedral meshing and sparse linear solves can be expensive; a frequency sweep or reduced-order model needs validation. ABC truncation remains a source of error. |
| **NEC-2 / NEC2C / PyNEC, wire MoM** | Thin-wire dipoles, whips, helices, Yagis and sub-GHz external antennas, including specified earth-ground models. | Thin-wire assumptions, feed and junction sensitivity, dense interactions, and no general faithful finite multilayer dielectric PCB representation. |
| **Surface MoM / quasistatics** | Surface MoM, including Puma-EM, is useful for supported conducting scatterers; FastHenry and FastCap estimate inductance/resistance and capacitance. | Puma-EM's documented capabilities must be checked for the actual feed and materials. FastHenry/FastCap are **not full-wave far-field antenna solvers**. |

NEC-4 is relevant to the MoM comparison but is **not an open-source equivalent of NEC-2**: LLNL distributes NEC 4.2 under licenses, including paid licenses for many users. Puma-EM describes surface MoM with a multilevel fast multipole accelerator and PEC-scattering capabilities; do not assume it solves arbitrary multilayer boards. FastHenry is magnetoquasistatic, and FastCap extracts capacitance. [10] [11] [12]

For a reproducible **offline** PCB-EDA pipeline, pin the solver, mesh generator, importer and dependencies locally. Export the complete copper, drill/via, solder-mask and stackup geometry from the board—not just the antenna net. KiCad can export STEP/XAO; `pcbmodelgen` and `gerber2ems` provide routes to openEMS, but importer output and mesh must be inspected. For Palace, use STEP/OpenCASCADE and Gmsh to create conformal volumes and correctly tagged physical surfaces/volumes. Archive the CAD revision, units, material data, port planes, solver version, mesh and scripts with Touchstone, field and far-field outputs. Visually and electrically check via connectivity, copper slivers, antipads, actual ground outline and gaps after conversion. [13] [14] [15]

### openEMS: mesh, boundaries and feeds

For a nonmagnetic, approximately lossless dielectric, a starting wavelength is

\[
\lambda_d \simeq \frac{c}{f_{\max}\sqrt{\epsilon_r}},\qquad
\Delta_{\max}\lesssim \lambda_d/15\text{ to }\lambda_d/20.
\]

Use the **highest frequency whose fields or harmonic response matter**, not just the fundamental. At **2.4 GHz**, \(\lambda_0\approx125\) mm; with \(\epsilon_r=4.4\), \(\lambda_d\approx60\) mm and the starting dielectric cell size is **3–4 mm**. A **0.30 mm** meander gap still needs local refinement—e.g. an initial **0.10 mm** cell, then refinement—because wavelength resolution does not resolve geometry. Feed gaps, shorting vias, metal edges, substrate thickness and solder-mask interfaces need independent checks. Use the metal-edge **1/3–2/3 rule**, align zero-thickness sheets and ports to mesh lines, and start with **1.3–1.5** adjacent-cell grading. Crucially, `SmoothMeshLines(..., ratio=1.5)` does **not** guarantee that every final neighbor ratio satisfies 1.5; inspect the result. The official general starting rule is \(\lambda/10\), so 15–20 cells is a more conservative project choice, not a solver guarantee. [1] [1]

Use `PML_8` as a starting open boundary; its eight boundary cells are **inside** the computational grid. Start with at least **\(\lambda_0/4\) of physical air from the radiator to the inner PML face**, using the lowest frequency being validated, plus the PML thickness, and move it outward to test sensitivity. Mur is cheaper but works best near normal incidence and is less reliable for oblique or near-field content. Padding is an engineering starting point, not a legal or universal accuracy requirement. At **13.56 MHz**, \(\lambda_0/4\) is about **5.53 m**: that illustrates why a radiation-box FDTD model of a small NFC coil can be impractical. For coupling and loss, first consider a validated quasistatic model; use full wave when radiation or the complete environment requires it. [2] [6]

A **50 Ω lumped port** is appropriate for a genuinely small feed gap with a defined return path and reference plane. A microstrip `MSL` port or coaxial transmission-line port models a mode on a length of line; mesh and geometry must support its probes and propagation direction. Model the actual SMA/transition when it affects the answer, and de-embed only a characterized line, not unknown connector or matching-network loss. A lumped feed is not automatically equivalent to a coaxial mode. [5] [5]

Set `EndCriteria=1e-4` or `1e-5` for **−40 or −50 dB energy** only as an initial run. High-Q structures need a longer check: repeat at **−60 dB or lower**, increase `NrTS`, verify that termination was by decay rather than the timestep cap, and inspect port waveforms. For a single mode with energy \(W(t)=W_0e^{-\omega_0t/Q}\), a **50 dB** energy reduction takes approximately \(1.83Q/f_0\): at **13.56 MHz, Q=100**, about **13.5 μs**, excluding excitation and transients. Frequency discrimination is also limited by record duration, roughly \(1/T\). Stronger decay alone does not prove a correct mesh or port. [16] [17]

Put the **closed NF2FF surface** around every radiating conductor and scatterer, in a homogeneous exterior, without cutting through metal or lossy material, and several cells inside the PML. A cable or body extending through that surface invalidates the assumed closed-surface transformation unless the model and formulation explicitly accommodate it. Integrate the sphere and compare radiated power with independent surface flux and accepted-minus-dissipated power. For copper, distinguish **PEC**—zero conductor loss—from a finite-conductivity sheet: the latter represents 35 μm foil through an approximate sheet model without resolving thickness, edges or roughness fully. Fit causal Debye/Drude/Lorentz material models to measured dispersion where bandwidth requires it; a constant loss tangent or a nominal FR-4 number is not automatically valid over harmonics. [3] [18] [4]

### Palace and MoM configuration

Palace solves frequency-domain driven fields on conformal tetrahedra and supports lumped and numerical wave ports. Its wave port must be a **planar, one-sided outer boundary**; define and inspect the modal field and reference impedance. For a frequency sweep, `AdaptiveTol > 0` enables a projection-based reduced-order model; **1e−3** is a documented starting point, not a guaranteed S11 or gain error. Compare full uniform solves near resonances, band edges and pattern extrema, and tighten both adaptive and linear-solver tolerances as needed. A conformal FEM mesh can be advantageous for curved SMA features, narrow-band resonances and thin PCB layers, but it does not eliminate low-frequency conditioning, meshing or open-boundary errors. NFC is principally a **near-field inductive-coupling** problem, not proof that FEM will always outperform FDTD. [7] [8]

For Palace v0.20, the tagged guide documents **first-order ABC** for driven/eigenmode cases and **second-order ABC only for 3D frequency-domain** problems. The latter improves the first-order approximation for certain TE fields, not all waves, and may be non-passive for sufficiently evanescent tangential fields. The same guide states PML is not implemented; an unversioned example mentions it, so verify the actual code and validation before relying on any PML claim. Enlarge and refine the ABC boundary and compare first/second order. Palace far-field extraction needs a closed surface enclosing sources and scatterers, with a suitable homogeneous exterior. Its v0.20 port normalization uses **1 W time-averaged incident power** for the specified driven ports: do not mix pre-v0.20 field/power normalization with current data. [65] [25] [67]

For NEC-2, start with segments **shorter than \(0.1\lambda\)** and **\(0.05\lambda\)** or shorter at feeds, bends and critical regions; avoid segments below roughly **\(0.001\lambda\)** and check the segment-length/radius ratio and thin-wire condition \(2\pi a/\lambda\ll1\). Align closely spaced parallel-wire segmentation. The Sommerfeld–Norton ground option models wire interactions near a lossy **infinite** earth; it is not a finite PCB ground or multilayer substrate, and NEC-2 applies different approximations to surface interactions. [9]

### Verification gates and benchmarks

These are **proposed project gates**, not certified tolerances:

1. Run coarse, medium and fine meshes, changing only one numerical family at a time. Record \(f_{\rm res}\), complex S11 and impedance across the whole band, radiation efficiency, peak realized gain and pattern cuts. A useful initial gate is **<1% shift in resonance**, **<1 dB difference in S11 near the specification crossing**, and **<0.5 dB peak realized-gain change** on the last refinement. Use complex S11 or absolute reflection error near a very deep null, where dB differences are ill-conditioned. Tighten gates to the actual product margin.
2. Independently vary PML/ABC distance and settings, feed model, angular integration grid, mesh around loss-bearing material, ring-down duration and FEM solver/interpolation tolerances. Require passive material and a passive network: for a one-port \(|S_{11}|\le1\); for power-normalized multiports check \(I-S^\dagger S\succeq0\), within numerical tolerance. Reciprocity applies only where the modeled materials and bias are reciprocal.
3. At a defined port surface, check \(P_{\rm rad}+P_{\rm loss}\approx P_{\rm acc}\), with separately accounted coupled-port loads and any other outward power. Significant violations or a large unexplained residual fail the model; finite tolerance is necessary for discretization and surface integration. Repeat after adding a lossy body.
4. Validate increasingly realistic structures: **thin half-wave free-space dipole**: \(D\approx1.64\), **2.15 dBi**, and about \(73+j42.5\,\Omega\) at exactly \(\lambda/2\); a resonantly shortened dipole is not exactly \(\lambda/2\). For a quarter-wave monopole over an **infinite PEC** plane, image theory gives approximately \(36.5+j21.25\,\Omega\), **5.15 dBi** directivity; a finite ground must be modeled and compared separately. [22] [23]
5. For a PCB benchmark, reproduce the **openEMS 32 × 40 mm probe-fed patch**, 60 × 60 × 1.524 mm substrate with \(\epsilon_r=3.38\), four substrate cells and 50 Ω feed—not a different inset-fed structure. Separately test an inset-fed patch against its published geometry and measurements. One study reported **2.45 GHz simulated versus 2.56 GHz measured**, a **4.5%** frequency difference, illustrating model/manufacturing uncertainty rather than a universal error bound. TI AN043's **15.2 × 5.7 mm** 2.4 GHz MIFA includes measured return loss and free-space/laptop configurations; reproduce its whole reference board and feed before comparing. [19] [20] [21]

## Radiation metrics, polarization and emissions

### Port and power definitions

At each frequency, with voltage and current referenced at the **same port plane**, \(Z_{\rm in}=V/I\). For a real reference impedance \(Z_0=50\,\Omega\),

\[
\Gamma=S_{11}=\frac{Z_{\rm in}-Z_0}{Z_{\rm in}+Z_0},\quad
S_{11,{\rm dB}}=20\log_{10}|\Gamma|,\quad
RL=-20\log_{10}|\Gamma|,\quad
VSWR=\frac{1+|\Gamma|}{1-|\Gamma|}.
\]

Here return loss is positive, whereas plotted S11 dB is negative. Define bandwidth by the contiguous frequencies meeting the stated threshold, not just the minimum: **−10 dB S11** means \(|\Gamma|\le0.316\), reflected power ≤10%, VSWR ≤1.925; **−6 dB** means \(|\Gamma|\le0.501\), reflected power ≤25.1%, VSWR ≤3.01. Fractional bandwidth is \((f_H-f_L)/f_{\rm ref}\), with the reference frequency stated. A 50 Ω reference is a convention, not a substitute for the radio's actual complex source impedance.

For a passive single port with real \(Z_0\), \(P_{\rm acc}=P_{\rm inc}(1-|\Gamma|^2)\), and

\[
\eta_{\rm rad}=\frac{P_{\rm rad}}{P_{\rm acc}},\qquad
\eta_{\rm tot}=\frac{P_{\rm rad}}{P_{\rm inc}}
=\eta_{\rm rad}(1-|\Gamma|^2).
\]

For peak phasors, \(P_{\rm acc}=\tfrac12\operatorname{Re}\{VI^*\}\); omit the half for RMS phasors. In an \(N\)-port model with all other ports terminated, distinguish power entering the driven port from net power accepted by the **whole** antenna network: with normalized waves, net accepted power is \(a^\dagger a-b^\dagger b\). Coupled power delivered to the other termination loads is not radiated power. [24] [67]

For homogeneous free space, calculate radiation intensity from peak complex far fields as

\[
U(\theta,\phi)=\frac{r^2(|E_\theta|^2+|E_\phi|^2)}{2\eta_0},\quad
P_{\rm rad}=\int_{4\pi}U\,d\Omega,\quad d\Omega=\sin\theta\,d\theta\,d\phi.
\]

Then \(D=4\pi U/P_{\rm rad}\), **IEEE gain** \(G=4\pi U/P_{\rm acc}=\eta_{\rm rad}D\), and **realized gain** \(G_{\rm real}=4\pi U/P_{\rm inc}=\eta_{\rm tot}D\). Use \(10\log_{10}\) for these power ratios in dBi. Palace supplies complex \(rE\); use its phasor normalization and exterior impedance. A pattern normalized to its own maximum cannot give absolute gain or efficiency. [25] [24]

### Patterns, polarization, UWB and MIMO

A **3D pattern** samples both complex transverse components over the full sphere; integrate with solid-angle weights and refine angular resolution until peak gain and total power converge. E-plane and H-plane cuts refer to the antenna's specified polarization and principal planes; azimuth/elevation depend on the device's coordinate system. They are not universally the same cuts, and two cuts cannot establish full-sphere efficiency or a deep null elsewhere.

For an illustrative **Ludwig-3** basis with +z boresight and +x reference at boresight,

\[
E_{\rm co}=E_\theta\cos\phi-E_\phi\sin\phi,\qquad
E_{\rm cross}=E_\theta\sin\phi+E_\phi\cos\phi.
\]

Specify boresight, reference axis and time convention; a rotated co-polar reference changes the labels. Circular components are proportional to \((E_\theta\pm jE_\phi)/\sqrt2\); label RHCP/LHCP only after defining propagation direction, viewing direction and phasor convention. Partial circular realized gain uses the appropriate component's \(U\). Axial ratio is \(AR_{\rm dB}=20\log_{10}(E_{\rm major}/E_{\rm minor})\): **0 dB** is ideal circular, and **≤3 dB** is a common GNSS design target, not an FCC pass limit. Pointing, handedness, pattern and ground/hand effects remain essential. [29] [30]

For UWB use the complex end-to-end transfer function \(H(f)\), including both antennas, separation and polarization, at stated reference planes: \(h(t)=\mathcal F^{-1}\{H(f)\}\) and group delay \(\tau_g=-d\,\mathrm{unwrap}(\arg H)/d\omega\). For real transmitted and received waveforms, a common system fidelity factor is the maximum absolute, energy-normalized cross-correlation over time shift:

\[
SFF=\max_\tau\frac{|\int s(t)r(t+\tau)dt|}
{\sqrt{\int|s(t)|^2dt\;\int|r(t)|^2dt}}.
\]

State pulse, angle, polarization, time window and whether free-space delay and instrumentation were removed. Fidelity measures waveform similarity, **not** received power or compliance; group delay becomes unreliable near a transfer-function null. [31] [31]

For a two-port antenna in an isotropic, equal-polarization environment, excite one port at a time with the other matched and retain common-reference **complex** far fields \(\mathbf F_i=(E_{\theta i},E_{\phi i})\):

\[
ECC_{12}=\frac{\left|\int_{4\pi}\mathbf F_1\cdot\mathbf F_2^*\,d\Omega\right|^2}
{\left(\int_{4\pi}|\mathbf F_1|^2d\Omega\right)
 \left(\int_{4\pi}|\mathbf F_2|^2d\Omega\right)}.
\]

For other channels, weight both polarizations by their angular power distributions and cross-polarization ratio. The popular S-only expression assumes lossless radiation and a specified isotropic environment; dissipative or body loss changes the relation between radiated and accepted power. **80% efficiency is a warning threshold, not a mathematical cutoff**: S-only ECC can mislead above or below it, and even low field-based ECC says nothing by itself about absolute efficiency. [26] [27]

Mean effective gain is environment dependent. For normalized angular densities \(p_\theta,p_\phi\), polarization power ratio \(X\), and **realized partial gains**, one convention is

\[
MEG_i=\frac{1}{1+X}\int_{4\pi}
[XG_{i,\theta}p_\theta+G_{i,\phi}p_\phi]d\Omega.
\]

State the normalization, device orientation and channel distribution. Under uniform equal-polarization illumination this convention gives \(MEG_i=\eta_{{\rm tot},i}/2\); changing the incident-power convention changes the reported reference. [28]

### Harmonics and radiated-emission screening

For each operating state, simulate the **assembled antenna's** realized gain at \(2f_0\), \(3f_0\), clock harmonics and relevant band edges, not only at the carrier. If a harmonic source's **available power at the antenna reference plane** is known, then \(EIRP_{\rm dBm}\approx P_{\rm av,dBm}+G_{\rm real,dBi}\). If the measured power is already **net accepted** by that antenna, use IEEE gain instead—do not count mismatch twice. With far-field conditions,

\[
E_{\rm dB\mu V/m}\approx104.77+EIRP_{\rm dBm}-20\log_{10}(r/\mathrm m).
\]

For illustration, **−20 dBm available** and **−2 dBi realized gain** yield **−22 dBm EIRP**, or about **73.2 dBμV/m at 3 m**. A **4.8 GHz** second harmonic of a 2.4 GHz source lies in an FCC restricted band; the §15.209 above-960-MHz general limit is **500 μV/m = 54 dBμV/m at 3 m**, subject to the applicable measurement provisions. This example indicates risk, not a measured failure. [32] [33]

A passive antenna model does **not** predict the transmitter's nonlinear harmonic generation, board-clock sources, cable/common-mode currents, chassis seam radiation, or the chamber receiver's RBW, detector, duty-cycle and orientation effects. Measure conducted source spectra and then perform calibrated radiated scans on the complete product with representative cables and worst-case modes. [68]

## Enclosures, bodies and exposure screening

### Assembly and detuning

Build a configuration matrix: bare board; board plus plastic; battery and display; metal bezel/heatsink and seams; each required cable length/routing; then representative hand/head/body positions. Model the real battery can or pouch stack and tabs, display ground and flex, screw/contact continuity, shielding cans, antennas' keep-outs and cable shields/terminations. Check cables both as intentional counterpoises and as possible common-mode radiators. A simulation without the actual connected cable cannot bound emissions when that cable radiates.

For **initial sensitivity sweeps only**, use approximately \(\epsilon_r=2.5–3.5\) for common unfilled ABS/PC or nylon and **1.5–3 mm** housing walls; sweep wall clearance, including **<5 mm**, wall thickness, loss tangent and material tolerance. FR-4 is a different glass/epoxy composite: one reported range is roughly **3.8–4.8**, varying with construction. Nylon moisture, carbon/metal fillers, colorants and coatings may materially change properties; obtain frequency-specific data. A downward shift of **2–8%** can be a useful *scenario to investigate*, not a general law: proximity and current distribution control even the direction. The cited mouse example's **100–200 MHz** shift is about **4–8% of 2.45 GHz**; it does not establish that all walls or 5 mm clearances cause that shift. [36] [37] [34]

Hands can detune, absorb and redistribute fields, and a practical **3–10 dB degradation sweep** is a stress scenario rather than a guaranteed range. In one wrist device, measured GPS-band efficiency changed from **63% to 33%**, about **−2.8 dB**, and gain from **2.5 to −1.2 dBi** with the hand phantom. Other placements differ; one study shows a hand can even improve a poorly matched reference link. Thus compare realized gain and TRP as well as S11, in several reproducible grips, rather than assigning a fixed hand penalty. [35] [69]

### Phantom properties and SAR

The following are **FCC KDB 865664 D01 v01r04 homogeneous target examples**, not measured properties of every actual tissue. The older table distinguishes head and body simulants; current test plans may use different harmonized tissue specifications. Confirm the applicable edition and phantom with the test lab. Density is **1,000 kg/m³** for these examples. [38]

| Frequency | Head \(\epsilon_r\) | Head \(\sigma\), S/m | Body \(\epsilon_r\) | Body \(\sigma\), S/m |
|---:|---:|---:|---:|---:|
| 900 MHz | 41.5 | 0.97 | 55.0 | 1.05 |
| 1,800–2,000 MHz | 40.0 | 1.40 | 53.3 | 1.52 |
| 2,450 MHz | 39.2 | 1.80 | 52.7 | 1.95 |
| 5,800 MHz | 35.3 | 5.27 | 48.2 | 6.00 |

Use a flat homogeneous phantom for initial body screening, or an appropriately positioned SAM head / representative hand for scenario studies; include the shell, spacing and dielectric loss. **CTIA OTA hand grips and FCC SAR test phantoms serve different purposes** and are not automatically interchangeable. FCC guidance identifies SAM for next-to-ear testing and, generally, a flat phantom for other body conditions; nonstandard phantom use can require pre-approval unless an applicable acceptance exists. [40] [39] [41]

For local tissue,

\[
SAR(\mathbf r)=\frac{\sigma|E_{\rm rms}|^2}{\rho}
=\frac{\sigma|E_{\rm peak}|^2}{2\rho}\quad [\mathrm{W/kg}].
\]

Compute **peak spatial-average SAR**, not simply peak voxel SAR: integrate absorbed power over a valid tissue mass and divide by that mass, searching the permitted positions. Preserve density, voxel dimensions and conductivity; normalize to the specified worst-case **time-averaged** input power, duty cycle and tune-up tolerance. Converge the field and averaging grid, phantom placement and total absorbed power. openEMS offers raw dump type 29 and 1 g/10 g postprocessing, but its own v0.37 documentation says **none** of its averaging methods has been validated to IEC/IEEE 62704-1. Do not use `autoRange` as proof of a global maximum. IEC/IEEE 62704-1:2026 describes validation and uncertainty for FDTD SAR; IEC/IEEE 62209-1528 covers measurement procedures. Accredited or otherwise accepted compliance evaluation may use validated computation where the authority permits it; an arbitrary offline model is not that validation. [42] [42] [43] [44]

### FCC exposure limits and exclusions

Under **47 CFR §1.1310(c)**, general-population limits include **1.6 W/kg peak spatial-average over 1 g** for head/body and **4 W/kg over 10 g** for specified extremities; whole-body average is **0.08 W/kg**. The often-quoted **2 W/kg over 10 g** belongs to other exposure frameworks and must not be substituted for the FCC 1 g limit. At **1.5–100 GHz**, the FCC general-population MPE table gives **1 mW/cm²**, subject to its exposure and averaging provisions; it is not a shortcut replacing required portable-device SAR below 6 GHz. [45] [45] [70]

For a single source, §1.1307(b)(3)(i)(A) provides a **≤1 mW available maximum time-averaged power** exemption from routine evaluation at any separation, subject to its conditions. A different SAR-based threshold applies from **0.3–6 GHz** and **0.5–40 cm**; compare the greater of applicable available time-averaged power and ERP with the rule's threshold. For example, the FCC D04 table illustrates approximately **3 mW at 2,450 MHz and 5 mm**, rounded; it is not a universal 3 mW limit. Use actual minimum separation, maximum tune-up power and simultaneous-transmitter rules. Exemption from routine evaluation does not mean exemption from exposure limits or documentation. The FCC's published transition permits either the identified D01 v06 or interim D04 v01 approach, without mixing them; check current status at filing. [46] [40] [40] [47]

## Regulatory and OTA pre-compliance

**Determine the applicable rule from product, frequency, modulation, duty cycle and deployment before comparing numbers.** The following are examples of distinct requirements, not a complete certification checklist. FCC rules referenced below were displayed by eCFR as current to **18 December 2026**; confirm the rule and guidance at filing. In November 2026 the FCC published amendments including §1.1307 and §2.1093, but their specified effective dates were delayed, so monitor for subsequent notices. [62]

| Framework and scope | Quantitative example | Essential qualifications |
|---|---|---|
| **FCC §15.247**, 902–928, 2400–2483.5 or 5725–5850 MHz | For qualifying digital modulation, **1 W** maximum peak conducted output, with the specified alternative measurement; **≥500 kHz** 6 dB bandwidth and **8 dBm/3 kHz** conducted PSD. | Antenna gain above **6 dBi** normally requires a 1-for-1 conducted-power reduction; fixed point-to-point and other cases have different conditions. FHSS limits depend on channel count and band. The result is not a universal 36 dBm EIRP authorization. |
| **FCC §15.249**, 902–928, 2400–2483.5 and 5725–5875 MHz | **50 mV/m** fundamental and **500 μV/m** harmonics, at **3 m**. | Above 1 GHz these are average field limits, with a peak constraint **20 dB** above the average limit; restricted-band and other rules also apply. This is a separate authorization path from §15.247. |
| **FCC §15.517**, indoor UWB | **−41.3 dBm EIRP in 1 MHz** average across 3.1–10.6 GHz; **0 dBm EIRP peak in 50 MHz** centered at the highest emission. | Indoor-only eligibility and bandwidth conditions apply. GPS bands 1164–1240 and 1559–1610 MHz also have **−85.3 dBm EIRP**, average with RBW at least 1 kHz; apply the complete out-of-band mask. |
| **EU EN 300 328 V2.2.2**, 2.4 GHz wideband equipment | Up to **20 dBm mean EIRP** for the relevant FHSS/non-FHSS equipment. | Bandwidth, PSD, channel access, adaptivity and equipment class matter. Check the Official Journal citation, restrictions and local spectrum rules. |
| **EU EN 300 220-2 V3.3.1**, non-specific sub-GHz SRD | For **868.0–868.6 MHz**, **25 mW ERP** and **≤1% duty cycle or polite spectrum access**, with the stated bandwidth conditions. | Other sub-bands have different powers and access rules; ERP is referenced to a dipole. |
| **ISED RSS-247 issue 4, amendment 1**, DTS at 902–928 / 2400–2483.5 MHz | **1 W conducted** and generally **4 W EIRP**; **500 kHz** minimum 6 dB bandwidth and **8 dBm/3 kHz** conducted PSD. | Fixed-link exceptions and device-specific requirements apply; RSS-Gen issue 6 also applies. Canadian exposure and host requirements are separate. |

Sources: FCC §§15.247, 15.249 and 15.517; ETSI EN 300 328 and EN 300 220-2; and ISED RSS-247. For the same linear radiated power, **EIRP dBm = ERP dBm + 2.15 dB**. [48] [49] [50] [51] [52] [53] [54]

Under **§15.205**, examples of restricted bands include **4.5–5.15 GHz** and **2483.5–2500 MHz**. Under §15.209, general field-strength limits include **100, 150 and 200 μV/m at 3 m** for 30–88, 88–216 and 216–960 MHz respectively, and **500 μV/m at 3 m above 960 MHz**, with the rule's edge and detector qualifications. Section 15.247 also specifies out-of-band attenuation and restricted-band compliance; do not use one harmonic limit for every rule or detector. For EU EMC, EN 301 489-1 supplies common methods and the applicable technology-specific part—e.g. **EN 301 489-17** for wideband data—addresses emissions and immunity; this is distinct from the spectrum standard and must be checked with its Official Journal restrictions. [32] [33] [71] [55] [56]

### Modular antennas and the host

Start with the actual grant, module integration instructions, approved antenna types/models, gain, matching circuit, feed trace, ground geometry, exposure separation and host restrictions. General Part 15 antenna substitution concepts—same type, equal or lower gain, and similar characteristics—do **not** override module-specific lists, UWB/other service exceptions, or RF-exposure evaluation. FCC KDB 996369 D01 says a changed antenna type for a Part 15 module requires an appropriate **Class II or III permissive change**; D02 Question 11 requires approved PCB trace designs and their dimensional/material boundaries. Increasing gain can also require power reduction and new emissions/exposure assessment. [58] [57]

Only the **grantee** can file a permissive change to its grant. If it will not, an integrator may seek an authorized change in FCC ID with the original grantee's permission and then the applicable change, or pursue a new authorization; a completely new certification is **not automatically necessary for every antenna change**. A permitted module does not eliminate final-host unintentional-emissions, simultaneous-transmitter or exposure obligations. Consult the grantee and a TCB before changing a PCB antenna, adding a different discrete antenna, or departing from the approved ground/trace design. [57] [58]

### OTA test and link closure

1. Calibrate the chamber, reference antenna, cable paths and polarization; document uncertainty, DUT fixture and all powered cables. Test relevant channels and modes at maximum authorized/tune-up settings; use free-space and applicable CTIA head/hand/wrist conditions. Measure both orthogonal polarizations over the sphere.
2. **TRP** is the integral of radiated intensity over direction and polarization, equivalently \((1/4\pi)\int EIRP(\theta,\phi)d\Omega\), in linear power units. If available power is **20 dBm** and total antenna efficiency is **40%**, illustrative TRP is **16.0 dBm**. Do not average dBm directly. CTIA describes TRP as all radiated power, independent of direction. [59]
3. **TIS** is a receiver OTA sensitivity metric, based on directional/polarization sensitivity at the specified error-rate criterion and the test plan's integration method. It includes the active receiver, noise, interference and desensitization; a passive EM model alone cannot establish it. CTIA specifies technology-specific test channels and procedures. [60] [61]
4. Close a stated directional link budget: \(P_{\rm rx}=P_{\rm tx,av}+G_{\rm tx,real}-L_{\rm path}+G_{\rm rx,real}-L_{\rm other}\), using consistent planes and polarization. Compare with conducted receiver sensitivity at the required packet/error rate, then subtract fading, body, orientation and measurement-uncertainty margins. Do not combine TRP as if it were peak EIRP, or substitute TIS for a single-direction sensitivity without the appropriate OTA method.

## Synthesis

**Recommended decision:** use openEMS for a broadband, scriptable reference workflow; add Palace where connector/enclosure curvature or narrowband FEM justifies independent cross-checking; use NEC-2 for appropriate external thin-wire structures and quasistatics for early NFC coupling analysis. Select among them on **geometry fidelity, bandwidth/runtime and validated error**, not nominal solver labels. The cited Palace documentation's PML inconsistency and openEMS SAR validation warning are reasons to pin versions and qualify the exact build. [65] [42]

**Release gates:** freeze the assembly and port definitions; pass mesh, boundary, duration and power-balance checks; compare at least one canonical benchmark and a relevant measured reference; then measure assembled S11, efficiency/pattern and worst-case operating configurations. Set numerical gates tighter than the design margin, but retain a separate manufacturing/material/fixture uncertainty budget. Passing a numerical gate is not evidence that the CAD or material model matches the product.

**Certification decision:** build a jurisdiction- and mode-specific limits matrix, preserve the module's approved antenna conditions, and obtain a documented RF-exposure determination. Use harmonic simulations to prioritize pre-scans, then perform calibrated chamber, EMC and OTA measurements and any required SAR/MPE evaluation. Recheck FCC, ISED, ETSI and CTIA editions at filing; no simulation result in this study establishes compliance. [57] [46] [61]

For methodological depth, the requested standard references are Taflove and Hagness, *Computational Electrodynamics*, 3rd ed.; Jin, *The Finite Element Method in Electromagnetics*, 3rd ed.; Harrington, *Field Computation by Moment Methods*; and Balanis's antenna-theory treatment. They explain the methods and definitions, but do not replace the version-specific solver and regulatory checks above. [63] [63] [63] [64]

## References

1. *Mesh — openEMS 0.37.0 documentation*. https://docs.openems.de/en/stable/concepts/mesh.html
2. *Boundary Conditions *. https://docs.openems.de/en/stable/concepts/bc.html
3. *Near-Field to Far-Field Transformation (NF2FF) *. https://docs.openems.de/en/stable/concepts/nf2ff.html
4. *Dispersive Materials *. https://docs.openems.de/en/latest/concepts/dispersive.html
5. *Ports *. https://docs.openems.de/en/stable/concepts/ports.html
6. *Numerical Method — openEMS 0.37.0 documentation*. https://docs.openems.de/en/latest/concepts/numerical_method.html
7. *Adaptive Frequency Sweeps for Driven Simulations · Palace*. https://awslabs.github.io/palace/stable/features/adaptive_driven_solver
8. *Configuration File Reference · Palace*. https://awslabs.github.io/palace/stable/config/reference
9. *Section II - Structure Modeling Guidelines - NEC2*. https://www.nec2.org/part_3/secii.html
10. *NEC, v4.2 - LLNL - Lawrence Livermore National Laboratory*. https://softwarelicensing.llnl.gov/product/nec-v42
11. *GitHub - Gjacquenot/Puma-EM: open source MLFMA (multi level fast multipole algorithm) or open source MLFMM (multi level fast multipole method) · GitHub*. https://github.com/Gjacquenot/Puma-EM
12. *Fast Field Solvers products*. https://www.fastfieldsolvers.com/software.htm
13. *GitHub - jcyrax/pcbmodelgen: Convert KiCAD PCB files to models for import in openEMS · GitHub*. https://github.com/jcyrax/pcbmodelgen
14. *Learn More *. https://docs.openems.de/en/stable/more.html
15. *PCB Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
16. *Simulation — openEMS 0.37.0 documentation*. https://docs.openems.de/en/stable/concepts/simulation.html
17. *Frequently Asked Questions *. https://docs.openems.de/en/latest/faq.html
18. *Properties *. https://docs.openems.de/en/stable/concepts/properties.html
19. *Simple Patch Antenna *. https://docs.openems.de/en/latest/octave/Tutorials/Simple_Patch_Antenna.html
20. *OAK 국가리포지터리 - OA 학술지 - Journal of information and communication convergence engineering - Design of Inset Microstrip Patch Antenna for Wireless Power Transmission at 2.45 GHz*. https://oak.go.kr/central/journallist/journaldetail.do?article_seq=11045
21. *AN043 -- Small Size 2.4 GHz PCB Antenna (Rev. D*. https://www.ti.com/lit/an/swra117d/swra117d.pdf?ts=1787158029236
22. *DN041 -- Using CC253X or CC254X with Dipole PCB Antenna*. https://www.ti.com/lit/an/swra421/swra421.pdf?ts=1789870753760
23. *Image Theory / Monopoles*. https://www.waves.utoronto.ca/prof/svhum/ece422/notes/14-monopole.pdf
24. *IEEE Std 145™-2013 (Revision of IEEE Std 145-1993), IEEE Standard for Definition of Terms for Antennas*. https://lso.fe.uni-lj.si/literatura/ar/IEEE%20Standard%20Antennas.pdf
25. *Extracting Fields in the Radiation Zone · Palace*. https://awslabs.github.io/palace/stable/features/farfield
26. *Envelope Correlation Coefficient of a Two-Port MIMO Terminal Antenna under Uniform and Gaussian Angular Power Spectrum with User’s Hand Effect*. https://www.jpier.org/ac_api/download.php?id=19011006
27. *Correlation coefficient calculations for MIMO antenna systems: a comparative study*. https://faculty.kfupm.edu.sa/ee/msharawi/MRF_2017_1.pdf
28. *Mean effective gain of antennas in a wireless channel*. https://lup.lub.lu.se/search/files/2900395/1599027.pdf
29. *Making Sense of Polarization with Ludwig’s Third Convention | Maurizio’s blog*. http://ziotom78.github.io/electromagnetics/2025/07/17/ludwig-polarization-definition.html
30. *TR 102 031-2 - V1.1.1 - Fixed Radio Systems; Point-to-point and point-to-multipoint equipment; Use of circular polarization in multipoint systems; Part 2: Antenna parameters*. https://www.etsi.org/deliver/etsi_tr/102000_102099/10203102/01.01.01_60/tr_10203102v010101p.pdf
31. *ieeexplore.ieee.org*. http://ieeexplore.ieee.org/document/5765468
32. *eCFR :: 47 CFR 15.205 -- Restricted bands of operation.*. https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.205
33. *eCFR :: 47 CFR 15.209 -- Radiated emission limits; general requirements.*. https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.209
34. *AN91445 Antenna Design and RF Layout Guidelines*. https://www.infineon.com/assets/row/public/documents/cross-divisions/42/infineon-an91445-antenna-design-and-rf-layout-guidelines-applicationnotes-en.pdf
35. *Built‐in antenna design for 2.4 GHz ISM band and GPS operations in a wrist‐worn wireless communication device - Chung - 2016 - IET Microwaves, Antennas & Propagation - Wiley Online Library*. https://ietresearch.onlinelibrary.wiley.com/doi/10.1049/iet-map.2015.0785
36. *(PDF) mmWave Radar Radome Design Guide - Texas Instruments*. https://www.ti.com/lit/an/swra705/swra705.pdf
37. *FR4 Dielectric Constant and Material Properties*. https://www.altium.com/solution/fr4-material
38. *SAR MEASUREMENT REQUIREMENTS FOR 100 MHz TO 6 GHz*. https://apps.fcc.gov/kdb/GetAttachment.html?desc=865664%20D01%20SAR%20Measurement%20100%20MHz%20to%206%20GHz%20v01r04&id=RUMcMDL7fmDLsdRSsbCNoA%3D%3D&tracking_number=28242
39. *Federal Communications Commission Office of Engineering and Technology Laboratory Division September 30 , 2026 PRE-APPROVAL GUIDANCE LIST 1. INTRODUCTION Under*. https://apps.fcc.gov/kdb/GetAttachment.html?id=UfCJ8hV%2FUN2Efsby16JfwA%3D%3D&desc=388624%20D02%20Pre-Approval%20Guidance%20List%20v18r09&tracking_number=28319
40. *Federal Communications Commission*. https://apps.fcc.gov/kdb/GetAttachment.html?id=Z0Stk%2FPOk2hqHgYJNt%2FRlQ%3D%3D&desc=447498%20D04%20Interim%20%20General%20RF%20Exposure%20Guidance%20v01&tracking_number=20676
41. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2026/03/CTIA-01.72-Near-Field-Phantoms-V9.0.0.pdf
42. *Specific Absorption Rate (SAR) *. https://docs.openems.de/en/v0.37.0/concepts/sar.html
43. *INTERNATIONAL STANDARD*. https://assets.vde-verlag.de/iec-normen/preview-pdf/info_iecieee62704-1%7Bed2.0%7Den.pdf
44. *62209-1528-2020 - IEC/IEEE International Standard ...*. https://ieeexplore.ieee.org/document/9231298
45. *47 CFR § 1.1310 Radiofrequency radiation exposure limits.*. https://www.ecfr.gov/current/title-47/section-1.1310
46. *47 CFR § 1.1307 Actions that may have a significant environmental effect, for which Environmental Assessments (EAs) must be prepared.*. https://www.ecfr.gov/current/title-47/section-1.1307
47. *447498 Mobile and Portable Device, RF Exposure, Equipment Authorization Procedures, 1.1307, 2.1091, 2.1093*. https://apps.fcc.gov/oetcf/kdb/forms/FTSSearchResultPage.cfm?id=20676&switch=P
48. *eCFR :: 47 CFR 15.247 -- Operation within the bands 902-928 MHz, 2400-2483.5 MHz, and 5725-5850 MHz.*. https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/subject-group-ECFR2f2e5828339709e/section-15.247
49. *47 CFR § 15.249 Operation within the bands 902-928 MHz, 2400-2483.5 MHz, 5725-5875 MHZ, and 24.0-24.25 GHz.*. https://www.ecfr.gov/current/title-47/section-15.249
50. *47 CFR § 15.517 Technical requirements for indoor UWB systems.*. https://www.ecfr.gov/current/title-47/section-15.517
51. *EN 300 328 - V2.2.2 - Wideband transmission systems; Data transmission equipment operating in the 2,4 GHz band; Harmonised Standard for access to radio spectrum*. https://www.etsi.org/deliver/etsi_en/300300_300399/300328/02.02.02_60/en_300328v020202p.pdf
52. *(PDF) ETSI EN 300 220-2 V3.3.1 (2025-03)*. https://www.etsi.org/deliver/etsi_en/300200_300299/30022002/03.03.01_60/en_30022002v030301p.pdf
53. *RSS-247 — Digital Transmission Systems, Frequency Hopping Systems and Licence-Exempt Local Area Network Devices in 902-928 MHz, 2400-2483.5 MHz, 5150-5350 MHz, and 5470-5895 MHz bands*. https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-247-digital-transmission-systems-dtss-frequency-hopping-systems-fhss-and-licence-exempt-local
54. *RSS-Gen — General Requirements for Compliance of Radio Apparatus*. https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-gen-general-requirements-compliance-radio-apparatus
55. *EN 301 489-17 - V3.3.1*. https://www.etsi.org/deliver/etsi_en/301400_301499/30148917/03.03.01_60/en_30148917v030301p.pdf
56. *Implementing decision - EU - 2025/893 - EN - EUR-Lex*. https://eur-lex.europa.eu/eli/dec_impl/2025/893/oj
57. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?A%20v02r02&desc=996369%20D02%20Module%20Q&id=NsneyWS9ztB2YSJ47YL%2BHQ%3D%3D&tracking_number=44637
58. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?desc=996369%20D01%20Module%20Certification%20Guide%20v04r02&id=PobVU%2B%2FX6V85SizKqImfeA%3D%3D&tracking_number=44637
59. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2026/03/CTIA-01.90-Informative-Reference-Material-V9.0.0.pdf
60. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2021/02/CTIA-01.20-Test-Methodology-SISO-Anechoic-Chamber-V6_0_4.pdf
61. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2026/03/CTIA-Certification-Wi-Fi-Alliance-Test-Plan-for-RF-Perf-Eval-of-Wi-Fi-Mobile-Converged-Devices-V9.0.pdf
62. *Full Text*. https://www.federalregister.gov/documents/full_text/html/2026/11/17/2026-23385.html
63. *Clemson Vehicular Electronics Laboratory: EM Modeling Books*. https://cecas.clemson.edu/cvel/modeling/info/books.html
64. *(PDF) ANTENNA THEORY - Index of /*. https://jontalle.web.engr.illinois.edu/Public/BOOKS/Balanis-AntennaTheoryAnalysis_Design3rdEd.05.pdf
65. *palace/docs/src/guide/boundaries.md at v0.20.0 · awslabs/palace · GitHub*. https://github.com/awslabs/palace/blob/v0.20.0/docs/src/guide/boundaries.md
66. *Numerical Method *. https://docs.openems.de/en/stable/concepts/numerical_method.html
67. *Release v0.20.0 · awslabs/palace*. https://github.com/awslabs/palace/releases/tag/v0.20.0
68. *An Investigation Into Measurement of Handset Antennas — IEEE Transactions on Instrumentation and Measurement, Vol. 54, No. 3, June 2005*. https://speag.swiss/assets/downloads/publications/Chen2005.pdf
69. *The hantenna: experimental assessment of the human hand as an antenna - Rueda Linares - 2018 - IET Microwaves, Antennas & Propagation - Wiley Online Library*. https://ietresearch.onlinelibrary.wiley.com/doi/10.1049/iet-map.2017.0402
70. *eCFR :: 47 CFR 1.1310 -- Radiofrequency radiation exposure limits.*. https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-1/subpart-I/section-1.1310
71. *47 CFR § 15.247 Operation within the bands 902-928 MHz, 2400-2483.5 MHz, and 5725-5850 MHz.*. https://www.ecfr.gov/current/title-47/section-15.247
