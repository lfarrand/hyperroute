# PCB Antenna Synthesis and Full-Wave Design Boundaries

## Executive Summary

- **Synthesis is a starting point, not antenna sign-off**: A validated reference layout or a closed-form model can produce a useful first geometry; neither establishes installed gain, polarization, or compliance. Silicon Labs reports that an initial printed-loop prototype can differ from simulation in resonant frequency by **5–10%**. [55]
- **NFC Q is application-specific**: For its TRF79xxA readers, TI suggests loaded **Q ≈ 7–10** for Type A/B/F and up to **18** for a Type V-only application; NXP gives different targets for a different reader architecture. These are design recommendations, not universal ISO limits. [6] [7]
- **The host ground is part of the radiator**: At **433 MHz**, the free-space quarter-wave is about **173 mm**. TI’s compact, BOM-tuned reference achieves **19.2% efficiency** in its single-band 433-MHz configuration, illustrating why a good match is not the same as high efficiency. [11] [12]
- **GNSS needs polarization and receiver co-design**: A patch must excite two orthogonal modes in quadrature for circular polarization. A commercial multiband example specifies zenith axial ratio of **1.0–2.5 dB typical**, while a different multiband product lists **3.87 dB at L1** on its specified ground plane. [59] [19] [18]
- **Copy the board conditions with the 2.4-GHz reference**: TI’s AN043 MIFA occupies **15.2 × 5.7 mm**; Infineon publishes a different **7.2 × 11.1 mm** MIFA for 1.6-mm FR-4. Neither footprint is a drop-in guarantee on an unrelated ground plane or stackup. [26] [27]
- **Multiband coverage is a coupled-mode problem**: One measured tri-band IFA uses a **20 × 5 × 0.8 mm** radiator on a **60 × 40 mm** ground plane and reports **64–90% efficiency across 5–7 GHz**. That performance is specific to the complete design. [29]
- **UWB delay is a system budget**: Channel 5 and channel 9 are centered at **6.4896 and 7.9872 GHz**, each **499.2 MHz** wide. Qorvo recommends less than **100 ps** group-delay variation over its stated band and useful orientations; this is vendor guidance, not a universal IEEE antenna requirement. [34] [35]
- **At 77 GHz, fabrication is electrical design**: A thin-substrate first-order patch model gives roughly **1.06 mm** resonant length. An assumed **±15–25 µm total length error** corresponds to roughly **∓1.0–1.6 GHz** in that model; real results require a stackup- and process-specific tolerance analysis. [60] [42]
- **Do not bake in universal mask or clearance numbers**: Two measured 2.4-GHz MIFAs shifted upward by about **0.8–0.9%** when mask was removed; a 433-MHz model predicted a larger shift. Clearance requirements also differ by topology and product. [47] [48] [50]

## HF coils, resonance, matching and bandwidth

**Takeaway:** Synthesize the coil’s low-frequency inductance, but measure its complex impedance with the ferrite, nearby metal, and enclosure installed before selecting the final tuning network.

### Coil geometry

Let the number of turns be \(N\), trace width \(w\), spacing \(s\), copper thickness \(t\), and \(\mu_0=4\pi\times10^{-7}\) H/m. For a **square** spiral, use outside and inside dimensions \(d_o,d_i\), mean dimension \(d_a=(d_o+d_i)/2\), and **dimensionless** fill ratio \(\rho=(d_o-d_i)/(d_o+d_i)\). ST AN2866 gives the modified-Wheeler starting estimate [1]:

\[
L\simeq\frac{2.34\mu_0N^2d_a}{1+2.75\rho}.
\]

For a **circular** spiral, with average radius \(a=(r_o+r_i)/2\) and radial winding width \(b=r_o-r_i\), ST gives

\[
L\simeq\frac{31.33\mu_0N^2a^2}{8a+11b}.
\]

Use metres and henries in both equations. These are isolated-coil, quasi-static estimates—not formulas for a coil over arbitrary metal or ferrite. For a nonsquare rectangle, use the geometry-specific formulation in NXP AN11276, or implement the Greenhouse segment method:

\[
L=\sum_i L_i+2\sum_{i<j}M_{ij},\qquad
M_{ij}=\frac{\mu_0}{4\pi}\int_i\!\int_j\frac{d\boldsymbol\ell_i\cdot d\boldsymbol\ell_j}{|\mathbf r_i-\mathbf r_j|}.
\]

The sign of \(M_{ij}\) follows current direction; the self term must use the conductor’s finite cross-section, not a singular filament integral. Include the actual underpass and leads. Greenhouse-based rectangular calculations explicitly sum positive and negative segment coupling. [3] [4]

**Accuracy boundary:** Mohan’s reported typical **2–3%** model error and approximately **5%** measurement agreement concern its tested planar inductor population and inductance—not installed NFC resonance or every PCB geometry. NXP and ST both recommend measurement-based matching. [2] [61]

### Capacitance, resonance and matching

Approximate the coil as \((R_s+j\omega L)\) in parallel with effective inter-turn/underpass capacitance \(C_p\). For low loss, \(f_\mathrm{SRF}\approx1/(2\pi\sqrt{LC_p})\); estimate \(C_p\) from a measured SRF and low-frequency \(L\), not from a universal capacitance-per-turn constant. ST reports a practical example: **926 nH**, **6.96 pF**, and **62.7 MHz** SRF. Its simplified unloaded-coil \(Q\) at 13.56 MHz is **34.8**. [5]

A first lossless tank estimate is \(C_\mathrm{total}=1/(\omega_0^2L)\). For **1 µH** at **13.56 MHz**, this is **137.8 pF**, including the relevant effective parasitic and IC capacitances. A tag’s IC capacitance, including its series/parallel equivalent, is part of the circuit; do not simply subtract a parallel capacitance from a series equivalent. For series resonance, \(Q_s\simeq\omega_0L/R_\mathrm{total}\); for a parallel resonator, \(Q_p\simeq R_p/(\omega_0L)\). Near resonance, a single lightly damped mode has \(Q_L\approx f_0/B_{3\mathrm{dB}}\). [62]

For example, with **1 µH**, **2 Ω** coil loss, and an idealized series target **\(Q_L=8\)**, total series resistance is **10.65 Ω**. The additional **8.65 Ω** is only the residual damping if the source, receiver and other losses contribute no resistance; otherwise subtract their equivalent losses first. These choices trade field strength and range against pulse shape and bandwidth.

**Q is not a protocol-wide constant.** TI’s device-specific starting point of **7–10** for ISO 14443 A/B or FeliCa and up to **18** for ISO 15693-only differs from NXP’s **15–20** guidance for the PN7160 matching setup. ST derives **Q ≤ 41** for one Type-A, 106-kbit/s timing approximation; that is not a blanket approval for faster modes or a substitute for waveform tests. Check actual mode, driver, sidebands, loading, and relevant ISO/NFC Forum conformance tests. [6] [7] [5]

For one symmetric differential EMC low-pass topology, each leg has series \(L_0\) followed by equal \(C_0\) to AC ground. Under ideal differential symmetry, the differential equivalent has \(2L_0\) and \(C_0/2\), giving \(f_c\approx1/(2\pi\sqrt{L_0C_0})\). Thus **330 nH per leg and 220 pF per leg** give about **18.7 MHz** before source/load effects. The actual filter, antenna and matching components must be solved together at carrier and sidebands; this nominal pole alone does not establish emissions or waveform compliance. Würth’s NFC note explicitly calls for a cutoff above the relevant upper sideband. [8]

An L/π network transforms the **measured complex antenna impedance** to the IC’s specified target—not automatically 50 Ω. A differential output needs a symmetric, device-specific network and common-mode/voltage checks; a single-ended output needs its own return and matching topology. Include driver current, capacitor voltage rating, losses, receive-divider loading and EMC filtering. ST describes a differential L matching topology and receive divider. [5]

Metal commonly lowers inductance and Q through eddy currents; ferrite can restore magnetic coupling but can substantially **increase both L and resistance**. NXP recommends, for its reader design, ferrite \(\mu_r'\) of **40–150** and \(\mu_r''<3\) at 13.56 MHz. Measure and retune in the final stack; there is no universal ferrite multiplier. [7]

## Sub-GHz and cellular electrically small antennas

**Takeaway:** Use free-space wavelength and small-antenna bounds to screen feasibility, then size the radiator *and its current-carrying ground* as an installed system.

| Application and frequency | Useful starting topology | Quantitative reference or constraint | Main release risk |
|---|---|---|---|
| 433 MHz ISM | Loaded/meandered monopole, helical PCB radiator, IFA or differential printed loop | \(\lambda_0/4\) ≈ **173 mm**; TI SWRA730 has a **43 × 25 mm** BOM-tunable radiator | Small volume, narrow bandwidth and loss |
| 868/915 MHz ISM | Meander monopole, IFA/MIFA, helical or loop | \(\lambda_0/4\) ≈ **86/82 mm**; TI DN024 monopole **38 × 25 mm**; DN023 IFA **43 × 20 mm** | Ground geometry and enclosure detuning |
| 698–960 MHz cellular/LPWAN | Loaded PIFA, loop/slot, switched-aperture structure or external element | Low-band antenna states may be tuned separately rather than simultaneously | Body/metal loading, switch loss and total efficiency |
| 1710–2690 MHz and 3300–3800 MHz cellular FR1 | Separate branches, coupled radiator, slot or tuned IFA | Verify all required bands and states; **3.3–3.8 GHz** needs components rated there | Coupling, coexistence and band-edge performance |

The sizes are radiator footprints unless a source says otherwise; they do not include a universal ground or keepout. TI’s DN024 is a **meandered monopole**, not an IFA; DN023 is its separate inverted-F design. AN043 and Silicon Labs AN1088 concern **2.4 GHz**, not sub-GHz. TI SWRA730 is a particularly useful 433-MHz counterexample to the idea that bandwidth or match proves efficiency: the reported single-band configuration has **22.8 MHz** bandwidth and **19.2% efficiency**, on the stated reference board. [9] [10] [11]

For an electrically small, single-mode, lossless radiator inside a sphere of radius \(a\), a commonly used Chu bound is

\[
k=2\pi/\lambda_0,\qquad Q_{\rm rad}\gtrsim(ka)^{-3}+(ka)^{-1}.
\]

Use the sphere enclosing the **radiating system**, including appreciable ground currents, not merely the trace. For a simple single-resonance approximation, loaded bandwidth rises as \(Q\) falls; under consistent stored-energy definitions, adding loss lowers total \(Q\) and radiation efficiency together. The bound is a feasibility screen, not an exact efficiency prediction for a lossy, multimode, tuned device. For an electrically small free-space loop of area \(A\), \(R_{\rm rad}\approx31{,}200(NA/\lambda_0^2)^2\) Ω is another first-order check; nearby ground and nonuniform currents invalidate its direct use. [12] [13]

A quarter-wave return dimension is a useful **starting comparison**, not a hard minimum or a universal guided-wavelength rule: current distribution changes with ground length, width, feed and surroundings. Microchip explicitly warns that changing its reference ground changes performance. A compact 433-MHz IFA example on a **51 × 28 mm** complete board measured **4.5 MHz** of 10-dB return-loss bandwidth and **−13 dBi peak realized gain**; a capacitive stub provided tuning in simulation. Its balun was used to suppress measurement-cable currents. [63] [14] [48]

For cellular, distinguish **feed impedance tuning** from **aperture tuning**: the latter changes the antenna’s current path or effective electrical length using switched capacitors/inductors or a tunable device. Taoglas’s 38 × 10 × 1.6 mm example uses four switched states for different low-band intervals; its stated low-band efficiencies are **16.6–21.0%**, versus **67.0%** for its cited 1710–2690 MHz state. Its **3.9 mm** all-layer clearance is specific to that product. A published metal-frame design uses **6 mm** ground clearance to cover the cited low, high and 3.4–3.8 GHz bands; it is not a transferable clearance rule. Account for switch insertion loss, off-capacitance, RF voltage, power, harmonics, bias routing, and each state’s transmit/receive bandwidth. The cited pSemi switch is specified only to **3 GHz**, so it is not evidence of suitability at 3.8 GHz. [15] [16] [17]

## GNSS circular polarization and front-end

**Takeaway:** Start patch dimensions analytically, but treat RHCP, low-elevation coverage, multipath rejection and low-noise reception as installed-antenna specifications.

The GPS reference frequencies are **L1 1575.42 MHz**, **L2 1227.60 MHz**, and **L5 1176.45 MHz**. Ceramic patches are useful when height and high permittivity permit a compact resonator; they are **not mandatory**. Published FR-4 stacked-patch examples also exist, with their own size, loss and axial-ratio trade-offs. Printed spiral or quadrifilar structures can supply circular polarization and broader angular coverage, but their frequency-dependent phase center, feed geometry, available volume and ground coupling must be validated; a flat trace alone is not automatically a compact, wideband quadrifilar antenna. [18] [64] [65]

For a conventional rectangular, thin-substrate dominant-mode patch, a useful transmission-line starting model is [22]:

\[
\begin{aligned}
W&\approx\frac{c}{2f_0}\sqrt{\frac{2}{\epsilon_r+1}},\\
\epsilon_{\rm eff}&\approx\frac{\epsilon_r+1}{2}+\frac{\epsilon_r-1}{2}\left(1+12h/W\right)^{-1/2},\\
\Delta L&\approx0.412h\frac{(\epsilon_{\rm eff}+0.3)(W/h+0.264)}{(\epsilon_{\rm eff}-0.258)(W/h+0.8)},\\
L&\approx\frac{c}{2f_0\sqrt{\epsilon_{\rm eff}}}-2\Delta L.
\end{aligned}
\]

Here \(h\) is patch-to-ground dielectric thickness. For a **generic linearly polarized** L1 patch with \(\epsilon_r=4.3\) and \(h=1.6\) mm, the model gives **\(W≈58.45\) mm, \(L≈45.61\) mm**. It is not a finished RHCP geometry. A simple inset-feed estimate is \(R_{\rm in}(y)\approx R_{\rm edge}\cos^2(\pi y/L)\); actual inset gap and probe inductance alter it. [23]

Single-feed truncated-corner or notched patches perturb two nearly degenerate, orthogonal modes so their fields have comparable amplitudes and approximately **90°** phase separation. A dual-feed patch instead uses two orthogonal feeds and a 90° hybrid, whose phase and amplitude balance add loss and tolerances. **AR < 3 dB** is a useful requirement over a specified frequency and angular sector, not an automatic consequence of matching. For ideal orthogonal fields in exact quadrature, a 3-dB AR corresponds to an amplitude ratio no worse than about **1.41:1**; with exactly equal amplitudes, phase error must be less than about **19.5°**. Handedness depends on feed phase, viewing direction and polarization convention—verify RHCP by a calibrated far-field measurement. Ground-edge diffraction, ceramic/PCB permittivity, mounting and enclosure shift both mode balance and pattern. [21] [20]

Place the LNA close to the antenna when noise sensitivity dominates; select filtering for the actual blocker environment. Friis’ relation, using **linear** noise factors and available gains, is

\[
F_{\rm total}=F_1+\frac{F_2-1}{G_1}+\frac{F_3-1}{G_1G_2}+\cdots.
\]

At the standard reference temperature, a matched **1 dB** passive loss before the first LNA adds approximately **1 dB** to the cascade noise figure; a filter after sufficient gain contributes less, but leaves the LNA exposed to blockers. u-blox gives an example of approximately **1 dB** sensitivity cost when moving a SAW ahead of the LNA, with higher input-power tolerance. Check noise match versus power match, ESD, out-of-band compression, intermodulation, bias tee, cable loss, receiver gain limits and separate L1/L2/L5 filter coverage. [24] [25]

## 2.4 to 7 GHz PCB antennas

**Takeaway:** Choose a characterized topology for the required pattern and volume, then preserve its entire reference environment or re-engineer it.

| Band/topology | Starting use | Reference evidence and boundary |
|---|---|---|
| **2.400–2.4835 GHz** IFA/MIFA | BLE, Wi-Fi, Zigbee, Thread; compact board edge | TI AN043/SWRA117D: **15.2 × 5.7 mm** MIFA on its dongle; retain its geometry and ground. [26] |
| **2.4 GHz** IFA | More space for potentially broader match | TI SWRU120D: **25.7 × 7.5 mm**, **1-mm FR-4** reference; reserve a π network. [28] |
| **2.4 GHz** compact MIFA/IFA | Space-constrained layouts | Infineon AN91445 gives **7.2 × 11.1 mm** MIFA and **4 × 20.5 mm** IFA examples, both for its **1.6-mm FR-4** layouts. [27] |
| **2.4 GHz** PIFA, folded monopole, dipole, slot | Select height, balanced feed and pattern to suit product | PIFA uses a plate and short; dipoles often need a balun; slots require a deliberate ground aperture. None is interchangeable with an IFA footprint. [63] [51] |
| **2.4/5/6 GHz** branched IFA or coupled monopole | Compact multiband device, with distinct current paths and coupled modes | A measured Wi-Fi 7 IFA uses **20 × 5 × 0.8 mm** and a **60 × 40 mm** ground; its efficiencies are specific to that assembly. [29] |
| **5–7 GHz** quasi-Yagi, slot, bow-tie, parasitic patch | Directional or wideband coverage where aperture permits | A channel-specific parasitic-patch example has upper-band measured bandwidths of **90 and 100 MHz**, not the whole 5–7 GHz span. [30] |

Use \(\ell\sim\lambda_g/4\) for an initially open-ended monopole/IFA current path and \(\ell\sim\lambda_g/2\) for a dipole or resonant slot as **mode-identification heuristics**. For a printed meander, local effective permittivity, inter-arm coupling, bends, short position and ground currents make the sum of copper segment lengths an unreliable exact electrical length. Move a trim stub or branch in a controlled sweep; retain the reference feed and short geometry.

A multiband design can combine separate branches, parasitic elements and higher modes. The desired 5-GHz and 6-GHz coverage is not guaranteed by making a 2.4-GHz arm one-third as long: coupled arms shift together, and higher modes can change pattern and polarization. A Wi-Fi 6E paper specifically combines several higher modes for **5.15–7.125 GHz** coverage. The United States’ unlicensed 6-GHz allocation spans **5.925–7.125 GHz** under applicable device-class rules; permitted bands and powers vary by jurisdiction. [31] [32]

For 2.4-GHz references, Silicon Labs AN1088 supplies different **0.8-mm and 62-mil** board variants and specifies shorting vias, no ground under its radiator, and solder mask as part of that particular design. TI and Infineon references use different **1.0-mm and 1.6-mm** constructions. Do not average dimensions across them or assume a universal frequency shift for changing board thickness: compare the **radiator-to-reference-plane spacing**, not just total board thickness. Keep the actual finite ground outline and recheck the assembled product. [33] [66] [27]

## UWB and millimeter-wave implementations

**Takeaway:** Broadband impedance alone is insufficient for ranging, and a mmWave array is an antenna-plus-feed-plus-manufacturing problem.

### UWB ranging

IEEE 802.15.4 HRP channel **5** is **6489.6 MHz** and channel **9** is **7987.2 MHz**, both **499.2 MHz** wide. The wider **3.1–10.6 GHz** UWB design range is not a requirement that every channel-5/9 ranging product cover the entire span. [34]

A circular/elliptical disc monopole uses a feed transition, radiator and **partial ground** to overlap modes; the disc diameter sets a rough low-frequency scale but cannot independently set both band edges. One published FR-4 example uses a **12-mm disc radius**, **34 × 50 × 1.6 mm** board and **1-mm feed/ground gap**, with a **simulated**, not measured, 3–11.6 GHz match. Vivaldi tapered slots offer directional broadband aperture at the cost of length; bow-tie dipoles offer broad impedance bandwidth but need a suitable balanced feed and mounting. [37]

For complex transfer function \(H(f,\theta,\phi)\), define

\[
\tau_g=-\frac{1}{2\pi}\frac{d\,\operatorname{unwrap}\arg H}{df},\qquad
\Delta\tau_g=\max\tau_g-\min\tau_g
\]

over an explicitly stated frequency and angle domain. State whether ripple is **peak-to-peak or ± about a mean**, and whether \(H\) includes one antenna, a two-antenna link, cable and filter. Qorvo recommends **<100 ps variation within 500 MHz over useful orientation angles**; a measured research antenna reports variations below **±100 ps**, which can be nearly **200 ps peak-to-peak**. Neither is a universal IEEE compliance limit. [35] [36]

At light speed **100 ps ≈ 30 mm one-way**; round-trip observables and calibration must be treated according to their ranging algorithm. A constant antenna delay can be calibrated, whereas frequency- and angle-dependent delay, multipath and filter dispersion create residual bias. For an ideal two-element AoA baseline \(d\), the geometric phase difference is approximately \(2\pi d\sin\theta/\lambda_0\), plus channel and antenna phase offsets. Measure complex patterns, phase-center behavior and coupling over angle, frequency and enclosure; calibrate antenna-to-antenna paths, not merely \(S_{11}\).

### 24/60/77–81 GHz arrays

Inset-fed patches, aperture/proximity-coupled patches, series-fed columns and corporate-fed arrays are viable, with different trade-offs. Series feeds save routing but exhibit frequency-dependent phase progression and beam squint; corporate networks allow amplitude/phase control but add line loss, junctions and area. A 77-GHz study used **10 patches per linear array**, RO3003 with **0.127-mm** substrate, and demonstrated a fabricated array; another used coupled patches on **100-µm LCP** layers. Keep simulated and measured results separate. [38] [39]

For an ideal quarter-wave transformer between real impedances \(Z_S\) and \(Z_L\), \(Z_T=\sqrt{Z_SZ_L}\). A 50-Ω equal-split Wilkinson uses two **70.7-Ω**, quarter-wave arms and a **100-Ω** output isolation resistor at its design frequency; actual resistor parasitics, line dispersion, junctions and coupling require EM extraction. Miter or round bends according to the feed technology and verify the transition. [40] [41] [67]

Array spacing and tolerance must be checked at the **highest** frequency and maximum scan. For a uniform free-space linear array scanned to \(\pm\theta_{\max}\), a common no-visible-grating-lobe starting criterion is \(d<\lambda_{0,\min}/(1+\sin\theta_{\max})\); element pattern, finite aperture and coupling still matter. At **81 GHz**, half a free-space wavelength is about **1.85 mm**.

For the patch model above with **77 GHz**, \(\epsilon_r=3.0\), and **0.127-mm** substrate, the derived starting values are **\(W≈1.377\) mm**, **\(L≈1.064\) mm**, **\(L_{\rm eff}≈1.187\) mm**. Holding other quantities fixed, \(\Delta f/f≈-\Delta L/L_{\rm eff}\): an assumed **±15–25 µm change in total resonant length** implies **∓0.97–1.62 GHz**. This is a sensitivity calculation, not a guaranteed measured shift, and a per-edge etch bias can change total length by twice the edge bias. A material/fabrication comparison reported up to **2.2 GHz** shift across materials and **1.2 GHz** across fabrication technologies for its 77/79-GHz samples. [42]

Rogers specifies RO3003 as ceramic-filled PTFE, with process **Dk 3.00 ± 0.04** and **tan δ 0.0010 at 10 GHz**; its listed design Dk differs, so use the appropriate frequency, method and supplier data. LCP and hydrocarbon laminates, including RO4350B or other qualified low-loss materials, are alternatives only after confirming properties and process at the operating band. Thin substrates reduce some surface-wave excitation but can narrow patch bandwidth and increase conductor-loss sensitivity; thick/high-\(\epsilon_r\) structures can support surface or substrate modes. Copper skin depth at **77 GHz** is approximately **0.24 µm** for bulk conductivity \(5.8×10^7\) S/m; foil roughness and finish therefore matter. Hammerstad–Jensen and Huray models are calibrated approximations: measurements have shown roughness loss exceeding simple-model predictions and affecting phase as well. [43] [44] [68]

## Stackup scaling, clearance and verification gates

**Takeaway:** A CAD system can deterministically check geometry and calculate model-based estimates, but must label electromagnetic performance as unverified until the relevant simulation and measurements are complete.

### Scaling and fabrication

For a fixed, simple resonant geometry, the useful first-order sensitivity is

\[
\frac{\Delta f}{f}\approx-\frac{\Delta L_{\rm eff}}{L_{\rm eff}}-\frac12\frac{\Delta\epsilon_{\rm eff}}{\epsilon_{\rm eff}}.
\]

This is local: changing substrate thickness also changes fringing and therefore \(L_{\rm eff}\) and \(\epsilon_{\rm eff}\); changing loss tangent mainly alters loss and Q but can also accompany dispersive changes. Copper weight affects finite thickness, edge shape and conductor loss, not just a nominal sheet resistance. For a simple exposed **microstrip** with \(\epsilon_r=4.3\), negligible copper thickness and no mask, the usual quasi-static 50-Ω model gives \(W/h≈1.960\). Thus the calculated feed widths for **\(h=0.8,1.0,1.6\) mm** are approximately **1.568, 1.960, 3.137 mm**, respectively. These are *not* CPWG widths, radiator dimensions, or fabrication-ready values; use the actual reference-layer separation and a stackup-aware solver. Infineon’s CPWG table, for example, gives a different width because it assumes a different field geometry. [45] [46]

A mask layer usually adds dielectric loading and loss; removing it may raise resonance but also changes corrosion protection and assembly. In one 2.4-GHz preprint’s measured MIFAs, the masked/unmasked resonances were **2.43/2.45 GHz** and **2.17/2.19 GHz**. A different 433-MHz paper’s **simulation** predicted **433→448 MHz** after mask removal. These examples do **not** support a universal **2–6%** downward shift at 2.4 GHz, or a universal greater percentage shift at 77 GHz. Model the actual LPI material, thickness and coverage; do not remove mask contrary to the selected reference without retuning. [47] [47] [48]

Finite ground changes impedance, current distribution, pattern tilt and sometimes resonance. Keepouts are topology-specific: a monopole or IFA may require **all-layer copper clearance beneath its radiator**; a conventional microstrip patch **requires its ground beneath the patch**; a slot requires a **defined opening in ground**, not indiscriminate ground removal. Keep the feed’s reference plane continuous up to its intended transition. For examples, Renesas suggests **5 mm** around its printed-antenna footprint as a starting rule, while Espressif recommends **15 mm in all directions inside the housing** for its stated ESP32 module placement case. Neither is a universal antenna-to-metal requirement. [49] [50] [51]

Place low-inductance ground vias beside shorting legs and shunt pads, but outside the radiator’s specified clearance. A fence pitch below approximately **\(\lambda_g/20\)** is a conservative Infineon RF-layout starting rule; TI discusses **well below \(\lambda_g/4\), often below \(\lambda_g/8\)** for its mmWave GCPW fence. These are layout heuristics, not proofs of isolation. Signal-via stubs, antipads, return vias and package pads are discontinuities: model them at high frequency, use blind/backdrilled transitions where appropriate, and do not apply digital-interface antipad dimensions blindly to RF. Avoid nearby clocks, DDR and high-speed buses; board-edge, hole, battery, fastener and metal clearances must come from the specific design or validated enclosure. [27] [52] [53] [54]

### Automated EDA checks and release evidence

| Gate | Deterministic tool output | What it cannot establish |
|---|---|---|
| **Geometry and stackup** | Check board outline, layer order, \(w,s,t,h\), copper weight, mask openings, turn count and positive inner coil dimensions; enforce fabricator minimums and tolerances. | Actual \(\epsilon_r(f)\), process variation, or resonance without a calibrated model. |
| **Topology-aware connectivity** | Check IFA feed and intentional short, differential symmetry, patch ground, slot continuity, via connectivity, no unintended copper or routes in assigned keepouts, and correct RF net/balun. | Current distribution, efficiency or RHCP. |
| **Feed and BOM** | Calculate model-based \(Z_0\), quarter-wave lengths, tank values, component SRF/rating margins and expected differential symmetry; flag stubs, discontinuous references and unpopulated tuning pads. | Broadband match when real components, coupling and IC impedance are unknown. |
| **Mechanical and manufacturing** | Check specified 3-D clearance to modeled parts, mounting holes, board edges and enclosure; compare etch/registration tolerances to feature and gap dimensions. | Detuning from an unmodeled battery, user hand, chassis, connector or cable. |
| **Simulation and test status** | Track solver model, mesh/convergence, component models, tuning states, material corners, calibration plane and required evidence. | Certification, gain, link range or phase-center accuracy from geometry alone. |

For the proposed release policy, **3-D full-wave analysis is mandatory before production release** for new irregular/finite-ground installations, strongly coupled multiband designs, GNSS RHCP/axial-ratio targets, UWB phase/delay or AoA, mmWave arrays and transitions, and material enclosure loading. A validated 2.5-D method may be appropriate for sufficiently planar substructures; an exact previously qualified design may justify a documented reuse exception. This is a conservative **engineering gate**, not a claim that physics requires one particular commercial solver. A closed-form model or faithful reference can be sufficient for a low-risk prototype when its assumptions are retained, but installed-product measurements remain necessary. Silicon Labs explicitly recommends both simulation and bench adjustment, while Espressif calls for simulation and real-world testing. [55] [56]

A **±2–5%** resonance error may be a project planning target only after calibration against that topology, stackup, geometry and manufacturing process. It is not a general guarantee, and a three-element π network cannot guarantee to recover radiation efficiency, bandwidth or polarization. Silicon Labs’ **5–10%** example and a 2.4-GHz MIFA study with a much larger deviation show why. [55] [47]

At the defined calibration plane, measure complex \(S_{11}\) across the whole band, with the radio isolated and the final housing, battery and relevant nearby parts installed. Check fixture/cable-current sensitivity, component tolerances and environmental extremes. For a real reference impedance, \(\Gamma=(Z_{\rm in}-Z_0)/(Z_{\rm in}+Z_0)\), return loss \(=-20\log_{10}|\Gamma|\), and mismatch efficiency is \(1-|\Gamma|^2\). Thus **−10 dB \(S_{11}\)** accepts **90%** of incident power, but accepted power can be dissipated: it is not automatically radiated. Measure total efficiency, realized gain, polarization and patterns in an appropriate OTA setup; add GNSS AR/phase-center, UWB delay/AoA, and mmWave beam/sidelobe testing as applicable. TI notes that even on-board VNA calibration has parasitic limitations, especially above 2 GHz. [57] [58]

## Synthesis

Choose by **electrical size, pattern/polarization, and validation burden**, not footprint alone. For NFC, start with a measured coil model and choose Q for the reader and protocols; for sub-GHz and cellular, allocate ground and enclosure volume before miniaturizing, and use aperture tuning only when its states and losses fit the link budget. For GNSS, prioritize installed RHCP, low-elevation performance and front-end noise/blocker tolerance over a superficially good match. For 2.4-GHz single-band designs, a faithful vendor reference with a tuning footprint is often the lowest-risk prototype; tri-band Wi-Fi, UWB and mmWave warrant coupled full-wave and tolerance analysis before release. [6] [11] [19] [29] [69]

**Recommended workflow:** freeze the required bands and operating states; select and preserve a complete reference or calculate a first geometry; run topology-aware DRC; model the real stackup and enclosure to the gate appropriate to the risk; prototype with accessible matching and calibration; then close VNA, OTA and protocol/system tests across manufacturing and environmental corners. If clearance or efficiency fails, enlarge the system, change topology, or move to an external antenna rather than claiming that an ideal match repairs an inadequate radiator. [66] [55] [54]

## References

1. *How to design a 13.56 MHz customized antenna for ST25 NFC/RFID tags - Application note*. https://www.st.com/resource/en/application_note/an2866-how-to-design-a-1356-mhz-customized-antenna-for-st25-nfcrfid-tags-stmicroelectronics.pdf
2. *Simple Accurate Expressions for Planar Spiral Inductances*. http://smirc.stanford.edu/papers/JSSC99OCT-mohan.pdf
3. *Rectangular coils optimization for wireless power transmission - Duan - 2012 - Radio Science - Wiley Online Library*. https://agupubs.onlinelibrary.wiley.com/doi/full/10.1029/2011RS004970
4. *NTAG Antenna Design Guide Rev. 1.8 — 23 October 2018*. https://community.nxp.com/pwmxy87654/attachments/pwmxy87654/nfc/6155/1/AN11276.pdf
5. *Antenna design for ST25R3916/16B, ST25R3917/17B, ST25R3918, ST25R3919B, and ST25R3920/20B devices - Application note*. https://www.st.com/resource/en/application_note/an5276-antenna-design-for-st25r391616b-st25r391717b-st25r3918-st25r3919b-and-st25r392020b-devices-stmicroelectronics.pdf
6. *Antenna Design Guide for the TRF79xxA (Rev. C)*. https://www.ti.com/lit/an/sloa241c/sloa241c.pdf?ts=1786885399542
7. *PN7160 antenna design and matching guide - NXP Semiconductors*. https://www.nxp.com/docs/en/application-note/AN13219.pdf
8. *ANP084 | Impedance Matching for Near Field Communication Applications*. https://www.we-online.com/components/media/o207264v410%20ANP084a%20EN.pdf
9. *DN024 -- 868 MHz, 915 MHz and 955 MHz Monopole PCB Antenna (Rev. E)*. https://www.ti.com/lit/an/swra227e/swra227e.pdf
10. *DN023 -- 868 MHz, 915 MHz and 955 MHz Inverted F Antenna (Rev. C)*. https://www.ti.com/lit/an/swra228c/swra228c.pdf?ts=1787764100326
11. *433 to 930-MHz and 2.4-GHz BOM Tunable PCB Antenna*. https://www.ti.com/lit/an/swra730/swra730.pdf
12. *Optimised antennas for small form-factor devices*. https://projekter.aau.dk/projekter/files/633758802/Optimised_antennas_for_small_form_factor_devices.pdf
13. *ISM-Band and Short Range Device Antennas (Rev. A)*. https://www.ti.com/lit/an/swra046a/swra046a.pdf
14. *Compact 433 MHz antenna for wireless smart system applications - Buckley - 2014 - Electronics Letters - Wiley Online Library*. https://ietresearch.onlinelibrary.wiley.com/doi/10.1049/el.2013.4312
15. *Universe*. https://www.taoglas.com/datasheets/PCS.50.A.pdf
16. *Compact Antenna for 4G/5G Metal Frame Mobile Phone Applications Using a Tuning Line | MDPI*. https://www.mdpi.com/2079-9292/7/12/439/htm
17. *AN47: PE613050 Tuning Control Switch DOC-73123-2*. http://www.psemi.com/pdf/app_notes/an47.pdf
18. *Multiband High Precision GNSS Stacked Patch Antenna*. https://www.taoglas.com/datasheets/GPDF5012.A.pdf
19. *ANN-MB3 Data sheet*. https://content.u-blox.com/sites/default/files/documents/ANN-MB3_DataSheet_UBXDOC-304424225-20333.pdf
20. *All-band High Precision GNSS Stacked Patch Antenna - Taoglas*. https://www.taoglas.com/datasheets/GPDF6010.A.pdf
21. *A wide axial-ratio beamwidth circularly-polarized oval patch antenna with sunlight-shaped slots for gnss and wimax applications | Wireless Networks | Springer Nature Link*. https://link.springer.com/article/10.1007/s11276-022-03093-8
22. *Rectangular Microstrip Antennas – A Tutorial*. https://www.wseas.org/multimedia/journals/communications/2020/a445104-074.pdf
23. *Introduction to Microstrip Antennas*. https://courses.egr.uh.edu/ECE/ECE5318/Introduction%20to%20Microstrip%20Antennas.pdf
24. *EE6323 Wireless System Design - Noise, noise figure and sensitivity*. https://www.ee.iitm.ac.in/uday/notes/wsd/noise.html
25. *GNSS Antennas Application Note*. https://content.u-blox.com/sites/default/files/products/documents/GNSS-Antennas_AppNote_%28UBX-15030289%29.pdf
26. *AN043 -- Small Size 2.4 GHz PCB Antenna (Rev. D*. https://www.ti.com/lit/an/swra117d/swra117d.pdf?ts=1758765659589
27. *AN91445 Antenna Design and RF Layout Guidelines*. https://www.infineon.com/assets/row/public/documents/cross-divisions/42/infineon-an91445-antenna-design-and-rf-layout-guidelines-applicationnotes-en.pdf
28. *2.4-GHz Inverted F Antenna (Rev. D)*. https://www.ti.com/lit/an/swru120d/swru120d.pdf?ref_url=https%253A%252F%252Fti.com%252Flit%252Fpdf%252Fswru120&ts=1796063945594
29. *Tri-Band Inverted-F Antenna for Wi-Fi 7 Laptops with Reduced Ground Plane Support*. https://www.mdpi.com/2079-9292/14/18/3601
30. *A compact single-layer tri-band directional antenna for Wi-Fi 6/6E applications | PLOS One*. https://journals.plos.org/plosone/article?id=10.1371%2Fjournal.pone.0359290
31. *Small Antenna Design of Triple Band for WIFI 6E and WLAN Applications in the Narrow Border Laptop Computer - Jhang - 2021 - International Journal of Antennas and Propagation - Wiley Online Library*. https://agupubs.onlinelibrary.wiley.com/doi/full/10.1155/2021/7334206
32. *Federal Register :: Unlicensed Use of the 6 GHz Band; Expanding Flexible Use in Mid-Band Spectrum Between 3.7 and 24 GHz*. https://www.federalregister.gov/documents/2025/03/06/2025-02962/unlicensed-use-of-the-6-ghz-band-expanding-flexible-use-in-mid-band-spectrum-between-37-and-24-ghz
33. *AN1088: Designing with an Inverted-F 2.4 GHz PCB Antenna*. https://www.silabs.com/documents/public/application-notes/an1088-designing-with-pcb-antenna.pdf
34. *©Rohde & Schwarz; High rate pulse ultrawideband physical layer testing and certification*. https://www.firaconsortium.org/sites/default/files/2024-01/rohde-schwarz-uwb-white-paper-jan-2024.pdf
35. *Application Note*. https://forum.qorvo.com/uploads/short-url/csp1kN4aVg8KDKuo8IpZKN4MGH3.pdf
36. *A Super‐Formula‐based compact ultra‐wideband antenna and its application to indoor real‐time positioning systems - Yang - 2022 - Microwave and Optical Technology Letters - Wiley Online Library*. https://onlinelibrary.wiley.com/doi/full/10.1002/mop.33418
37. *UWB Microstrip Line Feeding Planar Modified Circular Antenna 1 Introduction 3 Research Methodology 2 Literature Review*. https://jes.sumdu.edu.ua/wp-content/uploads/2018/02/jes_2018_01_e1-e4.pdf
38. *A low sidelobe 77 GHz centre‐fed microstrip patch array antenna - Chen - 2023 - IET Microwaves, Antennas & Propagation - Wiley Online Library*. https://ietresearch.onlinelibrary.wiley.com/doi/10.1049/mia2.12408
39. *77‐<fc>GH</fc>z mmWave antenna array on liquid crystal polymer for automotive radar and <fc>RF</fc> front‐end module - Kim - 2019 - ETRI Journal - Wiley Online Library*. https://onlinelibrary.wiley.com/doi/full/10.4218/etrij.2018-0163
40. *rf_book_fundamentals.dvi*. https://repository.lib.ncsu.edu/server/api/core/bitstreams/a20b497c-5449-44ad-a010-80b1becbe5ec/content
41. *Microwave_Engineering_Pozar.pdf*. https://ham.v4.si/books/microwave/Microwave_Engineering_Pozar.pdf
42. *Impact Analysis of High-Frequency Material and PCB Fabrication ...*. https://ieeexplore.ieee.org/document/9038424
43. *RO3003™ Laminates*. https://www.rogerscorp.com/advanced-electronics-solutions/ro3000-series-laminates/ro3003-laminates
44. */*. http://www.sonnetsoftware.com/support/downloads/publications/IMS2010_Roughness.pdf
45. *- Microstrip Antennas Rectangular Patch*. http://montoya.sdsmt.edu/ee483_583/notes/rect_patch_tl.pdf
46. *AN91445 Antenna Design and RF Layout Guidelines*. https://www.infineon.com/dgdl/Infineon-AN91445_Antenna_Design_and_RF_Layout_Guidelines-ApplicationNotes-v09_00-EN.pdf?fileId=8ac78c8c7cdc391c017d073e054f6227
47. *Preprint Pdf*. https://d197for5662m48.cloudfront.net/documents/publicationstatus/171495/preprint_pdf/f2f0e4bcd1c8fe0c9e6767b0221eeb37.pdf
48. *Compact 433 MHz antenna for wireless smart system applications - Buckley - 2014 - Electronics Letters - Wiley Online Library*. https://onlinelibrary.wiley.com/doi/full/10.1049/el.2013.4312
49. *AN-B-027: Designing Printed Antennas for Bluetooth Low Energy*. https://www.renesas.com/en/document/apn/b-027-designing-printed-antennas-bluetooth-low-energy?language=en&r=1601391
50. *PCB Layout Design - ESP32 - — ESP Hardware Design Guidelines latest documentation*. https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32/pcb-layout-design.html
51. *Compact Planar Antennas for 2.4 GHz Communication*. https://www.nxp.com/docs/en/application-note/AN2731.pdf?WT_ASSET=Documentation
52. *Design Considerations for Low-Cost Antennas*. https://www.ti.com/lit/an/spradj6/spradj6.pdf?ref_url=https%253A%252F%252Fwww.ti.com%252Fproduct%252FAWRL6432&ts=1795037327272
53. *TI mmWave Radar sensor RF PCB Design, Manufacturing and Validation Guide*. https://www.ti.com/lit/an/spracg5/spracg5.pdf?ts=1784526953291
54. *ESP32 - Hardware Design Guidelines - Technical Documents*. https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32/esp-hardware-design-guidelines-en-master-esp32.pdf
55. *AN639: Design of Printed Trace Differential Loop Antennas*. https://www.silabs.com/documents/public/application-notes/AN639.pdf
56. *ESP32 Hardware Design Guidelines | Espressif Documentation*. https://documentation.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32/pcb-layout-design.html
57. *Antenna Impedance Measurement and Matching*. https://www.ti.com/lit/an/swra726/swra726.pdf
58. *Compact Planar Antennas for 2.4 GHz Communication*. https://www.nxp.com/docs/en/application-note/AN2731.pdf
59. *Antennas - Navipedia*. https://gssc.esa.int/navipedia/index.php/Antennas
60. *60 and 77 GHz patch antennas: thin laminate, series feed | Wayphase*. https://wayphase.com/insights/patch-antennas-60-and-77-ghz-thin-laminate-series-fed
61. *PN7462 family Antenna design guide Rev. 1.1 — 12 February 2018*. https://www.nxp.com/docs/en/application-note/AN11706.pdf
62. *How to design an antenna for dynamic NFC tags - Application note*. https://www.st.com/resource/en/application_note/CD00232630-.pdf
63. *ISM Band Antenna Reference Design Application Note*. https://ww1.microchip.com/downloads/en/Appnotes/Atmel-42332-ISM-Band-Antenna-Reference-Design_Application-Note_AT09567.pdf
64. *Miniature antenna for GNSS satellite constellation reception | International Journal of Microwave and Wireless Technologies | Cambridge Core*. https://www.cambridge.org/core/journals/international-journal-of-microwave-and-wireless-technologies/article/miniature-antenna-for-gnss-satellite-constellation-reception/2FE5B49700F0EE3B47606ED3975C8FA3
65. *Antennas for High-Precision GNSS Applications*. https://abracon.com/uploads/resources/Abracon-Antennas-for-High-Precision-GNSS-Applications.pdf
66. *2.4-GHz Inverted F Antenna (Rev. D)*. https://www.ti.com/lit/an/swru120d/swru120d.pdf?ts=1786916224265
67. *PCBs Layout Guidelines for RF & Mixed-Signal | Analog Devices*. https://www.analog.com/en/resources/technical-articles/pcbs-layout-guidelines-for-rf--mixedsignal.html
68. *TI mmWave Radar sensor RF PCB Design, Manufacturing and Validation Guide*. https://www.ti.com/lit/an/spracg5/spracg5.pdf
69. *TI mmWave Radar sensor RF PCB Design, Manufacturing and Validation Guide*. https://www.ti.com/lit/an/spracg5/spracg5.pdf?ts=1785733132350
