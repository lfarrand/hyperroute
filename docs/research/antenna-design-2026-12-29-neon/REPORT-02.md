# Discrete Antennas and RF PCB Co-Design

## Executive Summary

- **The antenna includes the host**: Many chip and PIFA antennas couple strongly to the PCB ground and enclosure. Taoglas’s UWA.01 requires a **7.5 × 6 mm all-layer copper clearance** and recommends an **80 × 40 mm** ground plane; a different Johanson part explicitly requires no antenna ground clearance. Encode the selected part’s drawing, not a generic “chip antenna” rule. [1] [1] [3]
- **Placement is part-specific**: TDK lists both corner- and center-edge-mounted parts. Mechanical orientation, the designated feed, ground contact and surrounding metal must follow the actual antenna design. [5]
- **A connector footprint is a three-dimensional RF structure**: Pads, antipads, the connector body, via transitions and reference planes interact. Optimize the complete stackup and validate the assembled launch; a connector’s frequency rating alone is not a board-launch specification. [6] [6]
- **Matching is not equivalent to antenna efficiency**: Optimize using the installed antenna’s measured complex impedance and real component models. Account separately for reflected power, network loss and radiation efficiency; an excellent return loss can coexist with a poor radiator. [19] [20] [28]
- **Bandwidth has physical limits**: For the ideal parallel-RC case, the Bode–Fano bound limits the integral of achievable return loss over frequency. It is a feasibility screen, not a universal formula for every antenna. [17]
- **Calibration plane controls the answer**: Move the VNA reference plane to the actual network interface; simple port extension corrects delay but does not generally remove a mismatched or lossy launch. IEEE 370 provides a framework for PCB-interconnect characterization and de-embedding. [23] [70]
- **Isolation is not diversity**: An initial **−15 to −20 dB S21** goal can be useful, but neither low coupling nor a good two-port match proves low envelope correlation or good over-the-air performance. For lossy antennas use embedded far-field patterns, not the usual lossless S-parameter-only ECC formula. [30] [31]
- **Coexistence needs a blocker budget**: Wi-Fi/BLE scheduling, antenna isolation, transmitter noise, receiver blocking, filtering and simultaneous-radio tests address different interference paths. Select the budget from actual radios and operating states. [37] [34]
- **Automate constraints, not assumptions**: Connect part-specific keepouts and 3D envelopes to DRC, then feed measured Touchstone data into circuit optimization and EM verification. DRC can enforce geometry; it cannot certify impedance, efficiency or RF isolation. [50] [54]

## Discrete Antennas and Mechanical Integration

**Takeaway:** select the antenna and its reference geometry together, then verify the fully assembled product. The following figures are examples, not interchangeable rules for all antennas.

| Family | Electrical integration | Mechanical and CAD checks |
|---|---|---|
| Ceramic/LTCC/dielectric chip | Preserve the specified ground, clearance, feed orientation and match; use an RF model or measurement on the actual board. | Part- and layer-specific copper, via, component and enclosure keepouts. |
| Stamped-metal/PIFA/spring contact | Preserve the designed radiator height, feed and ground-short geometry, and local current return. | Contact working height, travel, land finish, housing tolerances and height-limited components. |
| FPC peel-and-stick/cable-fed | Characterize the antenna, adhesive, mounting surface and cable route together. | 3D wall placement, bend radius, metal/battery separation, cable retention and connector clearance. |
| LDS/MID | Co-design the patterned 3D radiator, enclosure and PCB-to-radiator contacts. | Import enclosure and antenna/contact models; check collision, contact travel and RF exclusion volume. |
| External coax-fed | Design the launch, cable and antenna as a system; the required counterpoise depends on the radiator. | Connector mating space, bulkhead thickness, torque, minimum cable bend and strain relief. |

### Chip antennas: ground, position and feed

Miniature antennas may behave as coupled resonators that excite currents on the host ground, not as independent radiators with invariant patterns. This is particularly important for monopole-like designs; it is **not** a claim that every dielectric chip antenna has the same radiation mechanism. For an ideal quarter-wave monopole, a conducting counterpoise provides an image-current path, so **λ₀/4 = c/(4f)** is a useful scale check. At 915 MHz it is about **82 mm**, at 1.575 GHz **48 mm**, and at 2.45 GHz **31 mm**. Real chassis currents, dielectric loading, multiple bands and the vendor’s actual topology can make a much shorter or differently shaped board work—or make a quarter-wave dimension inadequate. [12] [9]

For the Taoglas UWA.01 6–9 GHz example, the copper clearance is **7.5 mm wide × 6 mm long**, on **all layers below the antenna**, with a minimum **0.1 mm PCB-edge clearance**; the vendor recommends the center of the long edge and an **80 × 40 mm** ground plane. Use the designated RF feed and preserve any fine-tuning or other pins as specified; do not rotate or mirror a footprint without checking its feed and ground relationships. Place a provisioned π matching network near the feed and retain the specified 50 Ω line and surrounding ground vias. By contrast, Johanson’s 2450AT42E0100001E is an above-metal design whose example places ground beneath it. TDK’s catalog explicitly distinguishes corner from center-edge mounting. Thus an all-layer void, a top-layer-only void and ground under the part are **different product-specific designs**, not contradictory universal rules. [1] [1] [1] [3] [5]

For BLE/Wi-Fi, GNSS, UWB, sub-GHz or cellular parts, store the part number, band, reference board size, matching circuit, layer-specific exclusion polygons, feed orientation and test-environment assumptions in the component library. Where a product is used on a smaller board, re-characterize rather than interpreting a recommended board size as a guaranteed hard pass/fail boundary. Enclosure and human loading can shift the tuning: one KYOCERA AVX example reports about **30 MHz** detuning from **2 mm PC/ABS**, which is an example, not a general plastic correction factor. [4] [7]

### Metal, spring, flex and molded antennas

Taoglas’s MPA.257.A tri-band stamped PIFA has separate **RF-feed and ground pins**, recommends a **50 × 50 mm** reference ground plane and provisions for a π network. Preserve their relative spacing and the drawing’s height and under-antenna restrictions; another spring design can have more contacts. For a pogo or C-clip connection, combine worst-case PCB and housing tolerances to keep the contact within the manufacturer’s working-height and compression range, while preventing bottoming, loss of contact or an accidental short. Specify the contact manufacturer’s mating pad size, plating system, wear and corrosion requirements; gold over a suitable nickel barrier may be appropriate, but generic ENIG or a nominal gold thickness is not automatically a qualified repeated-contact finish. [2] [10] [11] [62]

For an FPC antenna, model the actual adhesive, wall curvature and plastic; position it away from metal, battery, display and noisy switching circuitry according to its own mounting guide. Keep the coax short and routed consistently, observe its specified bend radius and strain relief, and avoid crossing noisy DC–DC and digital structures. Vendor separation examples are starting points, not general exemptions from testing. A connectorized shield needs a short, low-inductance transition to the intended PCB ground; a soldered cable can work if the exposed inner conductor and shield termination are controlled and mechanically secured. Cable position itself can measurably change the antenna match. [13] [14] [66]

For LDS/MID, the radiator is formed on a molded three-dimensional surface. Import the vendor STEP housing, radiator/contact geometry and a separate RF clearance envelope into ECAD/MCAD; associate spring-contact land and keepout locations with the enclosure datum. Collision checking establishes physical clearance, **not** the RF acceptability of nearby plastic, metal or a changed contact inductance. Re-simulate and measure the assembled enclosure. [15] [69]

## Connector Launches and Coaxial Routing

**Takeaway:** define a launch by connector, board stackup, transition and fabrication tolerances, not by the connector family alone. SMA and RP-SMA differ in center-contact arrangement; SMP, MMCX, TNC and micro-coax families have their own mating and retention details. Verify the exact connector and cable drawing rather than assuming interchangeability. For example, an I-PEX MHF 4 product is specified to **9 GHz** and **1.2 mm maximum mated height**; other MHF variants differ. Connector catalog ratings are not guarantees of completed-board performance. [57] [58]

1. **Establish the transmission line.** Enter copper thickness, actual dielectric height, frequency-dependent dielectric properties and solder mask in a field solver. Choose grounded coplanar waveguide (CPWG) or microstrip with the intended impedance and continuous reference plane. The 50 Ω trace width is stackup-dependent, not a fixed number.
2. **Model the entire transition.** Import the vendor’s connector model, footprint and recommended launch. The center pad adds capacitance, while the pad, via, dielectric and neighboring grounds collectively set the transition. Sweep the **individual reference-layer antipads**, ground-ring geometry and pad/trace taper together, while maintaining annular-ring, drill and assembly constraints. Do not blindly remove every underlying ground plane: it can disrupt the return path. Samtec emphasizes that the connector and board form a coupled 3D structure; there is no universal antipad diameter or taper length. [6] [6]
3. **Control the return.** Stitch CPWG grounds and the connector ground to the reference plane, including adjacent to a layer change. A preliminary fence pitch of **λg/10 to λg/20** is a useful conservative starting range, not a universal compliance criterion. Here λg ≈ c/(f√εeff), using the relevant propagation mode and the highest frequency of concern. For illustration, at **6 GHz** with εeff = **3**, λg/20 is about **1.44 mm**; at **40 GHz** it is about **0.22 mm**. Ground-via placement is also constrained by launch geometry, clearance to the signal pad, fabrication, leakage modes and EM results. A very small pad-to-via distance can violate manufacturing clearance or perturb the impedance. [26] [27]
4. **Distinguish launch types.** A vertical through-hole connector can introduce a plated-via barrel and unused stub; its antipads, ground return and any backdrill or blind-via option need 3D analysis. An edge launch avoids a long vertical signal via but remains sensitive to board thickness, edge tolerance, ground contacts, pad shape and connector pin. Specific catalog examples include through-hole SMA products rated into the **12.4–18 GHz** range and end-launch families with higher-frequency variants; a **40 GHz 2.92 mm** connector is not automatically an SMA launch. Compare part-specific, measured S11/S21 through the desired **6, 18 or 40 GHz** band—not connector names alone. [59] [56]
5. **Check assembly.** Reserve the manufacturer’s wrench and mating volume, bulkhead clearance, board-edge and cable bend constraints. Use the specified torque and connector-care procedure for that exact part; do not transfer a torque value to a micro-coax snap connector. Ensure the cable cannot pull the RF land or mating jack. [16]

A whip or monopole may require the specified chassis/counterpoise: Taoglas’s 915 MHz FW.95 is specified on a **30 × 30 cm** ground plane and recommends a different antenna where one is unavailable. A dipole is balanced and may need a **balun/common-mode choke** to prevent the outside of the unbalanced coax becoming an unintended radiator; a monopole or helical design may instead deliberately use a chassis or cable return, depending on construction. Select any ferrite or choke for impedance at the actual common-mode frequencies and test its heating, loss and effect on the installed pattern—there is no universal ferrite placement or value. Avoid noisy cable routes and preserve the intended connector-to-chassis RF bond. [8] [12]

## Matching Synthesis and Real Component Models

**Takeaway:** synthesize from the impedance at a defined reference plane, then optimize the complete lossy and tolerance-sensitive implementation. A 50 Ω antenna port is a common target, not a substitute for an RFIC’s specified complex, possibly differential, optimum load. An RFIC optimum may depend on power, bias and operating mode; a differential interface also requires an appropriate differential network or balun. Conjugate matching for maximum small-signal power is not necessarily the RFIC manufacturer’s specified large-signal PA load.

For a real reference resistance Z₀, use Γ = (Z − Z₀)/(Z + Z₀), return loss **RL = −20 log₁₀|Γ|**, and VSWR = (1 + |Γ|)/(1 − |Γ|). RL = **10 dB** means |Γ| ≈ **0.316** and **10% of incident power is reflected** at that plane. It says nothing by itself about the fraction of accepted power that is radiated.

For a simple lossless L match between real resistances RH > RL at one frequency, an initial loaded quality factor is **Q = √(RH/RL − 1)**; series reactance magnitude is **QRL**, and shunt reactance magnitude is **RH/Q**. For example, matching **25 Ω to 50 Ω at 2.4 GHz** gives Q = 1, a **+j25 Ω series reactance** and a **−j50 Ω shunt reactance on the 50 Ω side**: approximately **1.66 nH series** and **1.33 pF shunt** before parasitics. Reversing the reactance signs gives the alternate high-pass form. These values are illustrative and must be re-optimized on the physical board. Higher impedance ratios generally demand higher Q and narrower instantaneous bandwidth. [18]

Search both L orientations, π and T networks; π/T add degrees of freedom for harmonic behavior, impedance transformation and bandwidth but also add loss, parasitic sensitivities and assembly cost. For complex Zant(f), synthesize at a center frequency or fit a frequency-dependent model, then optimize all required bands simultaneously. A dual- or tri-band solution may need extra resonant branches or switching; a single three-element π does not guarantee independent control of all bands. Use actual band-edge and stopband points and preserve passivity and component voltage/current limits. Commercial matching tools support topology synthesis and component-aware optimization; automated synthesis proposes candidates, not proof that the antenna has sufficient bandwidth. [25] [63] [64]

**Physical bandwidth limit.** For an ideal parallel R–C load driven through an otherwise lossless passive matching network, one common Bode–Fano form is

\[
\int_0^\infty \ln\!\frac{1}{|\Gamma(\omega)|}\,d\omega\le\frac{\pi}{RC}.
\]

If |Γ| is bounded by Γmax over a bandwidth B in hertz, a necessary condition is **B ln(1/Γmax) ≤ 1/(2RC)**. For R = 50 Ω and C = 1 pF, the idealized bound is roughly **8.7 GHz at 10 dB RL**, or **4.3 GHz at 20 dB RL**. This is a loose theoretical ceiling for that *specific equivalent circuit*, not a prediction of practical antenna bandwidth; other load models and constraints need the corresponding bound. Resistive loss can improve observed S11 by dissipating power, rather than delivering it usefully. [17]

**Model selection and yield.** Import manufacturer .s2p data or valid equivalent circuits for the selected inductor and capacitor, including frequency-dependent Q, ESR, ESL, self-resonant frequency and package effects. Murata and Coilcraft provide RF models, but component-only data generally do not include the finished board’s pads and return vias; substrate- and pad-scalable models or an extracted layout are preferable when available. Above or near SRF, confirm model validity and whether the part still behaves as intended. The imperial 0402, 0201 and 01005 sizes have different pad geometries, but there is no defensible universal pad-capacitance number or ordering independent of stackup and footprint. Even **0.05 pF** has |XC| ≈ **490 Ω at 6.5 GHz**, so seemingly small parasitics can matter. [19] [20] [21] [22]

Quantize candidate values to **actually stocked** part numbers and their available nominal series; IEC 60063 defines E-series for resistors and capacitors, while RF capacitor and inductor catalogs may use other increment schemes. Run Monte Carlo over specified component tolerances—for example ±1%, ±2% or an absolute ±0.05 pF where the part datasheet says so—plus substrate, solder, assembly, antenna and enclosure variation. Add corner/worst-case analysis for correlated extremes and record pass rate only after defining the joint distribution and acceptance bands. Optimize both match and **transducer gain** with the real source and load; 50 Ω |S21|² alone is not generally the network’s delivered-power ratio with mismatched ports. [65] [67]

A series DC block must meet RF loss, bias and voltage requirements; a shunt inductor may provide a DC discharge path but its RF impedance, SRF and current path must be included in the match. A shunt inductor alone is not a complete ESD qualification. Place an appropriately rated protection device close to the exposure point with a low-inductance ground path, and include its capacitance, clamping behavior and the filter/LNA damage limits. [60] [61]

## VNA Tuning and EDA Automation

**Takeaway:** make the measured antenna plane, simulated network plane and physical pads the same plane. Tune with the final enclosure, battery, cable route and representative nearby materials installed.

1. **Create a measurable board.** Place the π or T provision directly at or very near the antenna feed, subject to the antenna vendor’s reference layout. Keep series pads in line with the controlled-impedance path; minimize shunt branch length and put a low-inductance ground via at each shunt return where fabrication allows. Do not leave a long unterminated shunt stub. Populate the initial series path with the specified component or a suitable jumper and leave unused shunts open. Reserve repeatable test access and independently laid-out calibration structures.
2. **Calibrate and locate the plane.** Calibrate the VNA at its coax ports with appropriate standards, then use characterized on-board open/short/load and/or through structures, with the same stackup and launch, to move the reference plane to the network interface. A simple electrical-delay/port-extension operation removes an idealized phase delay; it cannot, by itself, undo fixture mismatch, frequency-dependent loss or radiation. An open or short stub alone does not fully characterize an arbitrary lossy two-port fixture. IEEE 370 includes methods and quality checks for PCB interconnects up to **50 GHz**; 2×-thru approaches require suitable fixture assumptions and validation. [23] [24] [70] [71]
3. **Measure and solve.** Export the installed antenna as `.s1p`, preserving reference impedance, frequency range, power level and plane. Export the transition or network as `.s2p` when a two-port characterization is needed. Check calibration residuals, repeat connection and cable routing, and assess whether the VNA sweep and any network model cover all bands. Cascade the measured antenna with ideal topology candidates, then with real vendor models and board parasitics. Search discrete bill-of-material values, minimize weighted band-edge mismatch and delivered-power loss, and retain alternatives that meet harmonic and robustness constraints.
4. **Close the loop.** Install the proposed components, remeasure S11 and, where accessible, the two-port network; update the model and repeat. Measure radiated efficiency and pattern independently. Log the stackup revision, artwork, enclosure, temperature, population options, calibration standard and Touchstone plane alongside every tuning result. A design that meets return loss but fails radiated performance requires a radiator/ground/enclosure change, not necessarily another matching iteration.

**CAD implementation.** In Altium, use object-specific and layer-specific keepouts, component-clearance rules and 3D bodies; in KiCad, use rule areas with the appropriate prohibitions for tracks, vias, pads and copper fills on **each intended layer**, plus custom rules and command-line DRC. Verify the actual resulting filled copper rather than assuming a schematic keepout blocks all objects. Altium supports 3D clearance checks; KiCad’s ordinary courtyard DRC is not equivalent to a full 3D RF/enclosure check. Cadence Allegro’s RF option and ADS support RF layout/simulation workflows; link the layout and stackup to an appropriate 2.5D or 3D solver and back-annotate validated changes. [53] [54] [55] [68] [50]

A practical automation pipeline is: **library metadata → transform part-local keepouts to board coordinates → DRC/3D checks → extract stackup and layout → EM/circuit co-simulation → import measured Touchstone → discrete-value and tolerance optimization → BOM/layout update → regression DRC and measurement**. Record solver and model versions and require engineering review of generated changes. These are proposed integration steps; availability and licensing of individual tool features vary. [51] [52]

## RF Front-End and Shielded Layout

**Takeaway:** control both the intentional RF path and all unintended return and bypass paths. A trace with a nominal 50 Ω width is not enough if its ground reference, filter ports or shield seams are discontinuous.

| Block | Layout and verification focus |
|---|---|
| SPDT/SP4T switch | Preserve each RF port’s reference layout and specified DC blocks, bias and controls; ground the exposed pad with the recommended via array. Measure insertion loss, isolation, return loss, power handling and harmonics in each state and with realistic terminations. |
| Diplexer/triplexer | Place close to the intended junction; follow each port’s designated band and termination. Check common-port match, interband isolation, insertion loss and power in every radio state. Avoid coupling directly around the component. |
| SAW/BAW filter | Use vendor-recommended ground pads and short, low-inductance vias. Keep input and output separated so board coupling does not bypass the intended stopband. Include temperature, power and ESD limits. |
| Balun | An integrated LTCC balun saves area but its specified impedance, frequency range, loss and ground environment still matter. A discrete balun gives tuning freedom but is sensitive to parasitics and symmetry. Preserve differential-line symmetry and measure amplitude/phase balance. |
| Harmonic low-pass filter | Place at the specified PA output reference plane; provide compact series/shunt connections and ground returns. Evaluate 2nd/3rd harmonic attenuation, loss, voltage/current and large-signal behavior with the actual PA load and switching state. |
| PA/LNA FEM | Follow the reference stackup, 50 Ω portions, bias decoupling, pad/via pattern and thermal copper. Separate sensitive LNA input and high-power PA output; assess stability, power, noise figure and nonlinear blockers. |

Qorvo’s FEM and switch examples emphasize controlled-impedance routing, separation and grounded pad/via structures; EPCOS filter guidance emphasizes grounding and avoiding input-to-output coupling. TI’s balun reference stresses stackup and layout symmetry. These are device-specific instructions: do not route a differential or explicitly non-50 Ω device pin as a generic 50 Ω line merely because the surrounding system is 50 Ω. [44] [45] [46] [47]

For a shield can, create a continuous grounded perimeter where practicable, with solder-mask openings for the specified soldered frame and a ground-via fence. Provide a controlled, manufacturable feed-through or notch transition without leaving an unnecessary long slot; model the transition and preserve the transmission-line return. Avoid routing an unfiltered sensitive line around the can’s ground boundary. A shield can is also a resonant cavity. As a first approximation, an ideal rectangular, uniformly filled cavity has modal frequencies

\[
f_{mnp}=\frac{c}{2\sqrt{\epsilon_r\mu_r}}
\sqrt{(m/a)^2+(n/b)^2+(p/d)^2},
\]

with dimensions a, b, d in metres and only physically permitted nonzero TE/TM mode combinations. Real apertures, PCB dielectric, vias and components shift the modes and leakage; use the equation to flag risk, then simulate or measure. Partitioning, changing dimensions, improving the seam or adding appropriately placed grounding can change the result. IEEE 299 addresses shielding-effectiveness measurement; do not treat a cavity estimate as a certified shielding value. [49]

Ground continuity is critical, but extra copper or a via fence alone cannot guarantee isolation: coupled traces, component input–output bypass, enclosure currents and shared supply impedance remain. Measure S-parameters and nonlinear performance for the assembled, biased RF chain, including realistic port terminations and temperature. [48] [27]

## MIMO and Multi-Radio Coexistence

**Takeaway:** design and measure matching, coupling, efficiency, radiation patterns and interference as separate quantities. A practical first iteration might target antenna **S21 below −15 to −20 dB**, but the required isolation is system-dependent; it must ultimately satisfy receiver blocking, transmitter noise and MIMO throughput budgets. Rough **λ₀/2** spacing is a starting point, not a requirement: polarization and pattern diversity, chassis currents and enclosure geometry matter. [34] [34]

If spacing is limited, evaluate neutralization lines, parasitic elements, ground slots or defected-ground structures and decoupling networks. A neutralization path is designed to create an opposing coupled field/current; ground modifications change the chassis modes. Each technique can improve one isolation metric while worsening antenna efficiency, matching, bandwidth or another band. Re-optimize the antennas and front-end together and compare *radiated* results rather than selecting the lowest S21 alone. [35] [36]

### Metrics that must not be conflated

For two embedded vector far-field patterns **F₁** and **F₂**, with the other port terminated in the stated reference impedance, the uniform-isotropic, polarization-inclusive pattern overlap is

\[
\rho_e=\frac{\left|\int_{4\pi}\mathbf F_1(\Omega)\cdot\mathbf F_2^*(\Omega)\,d\Omega\right|^2}{\left(\int_{4\pi}|\mathbf F_1|^2d\Omega\right)\left(\int_{4\pi}|\mathbf F_2|^2d\Omega\right)}.
\]

For a non-isotropic propagation environment, use the appropriate angular and polarization weighting/cross-polarization model rather than the unweighted integral. The commonly used two-port approximation, under the lossless-radiator and isotropic-field assumptions, is

\[
\rho_e\approx\frac{|S_{11}^*S_{12}+S_{21}^*S_{22}|^2}
{(1-|S_{11}|^2-|S_{21}|^2)(1-|S_{12}|^2-|S_{22}|^2)}.
\]

**Do not use this expression uncritically for lossy antennas.** Absorption makes the apparent missing port power include heat as well as radiation, so the lossless inference from S-parameters can give a misleadingly low or otherwise incorrect ECC. Obtain complex 3D embedded patterns by calibrated measurement or validated full-wave simulation, including losses, and report efficiency alongside ECC. Low ECC also does not compensate for two inefficient antennas. [29] [30] [31]

**Mean effective gain (MEG)** is the average received power available from an antenna relative to the incident channel power under a stated angular/polarization distribution. It depends on the environment and includes the relevant realized antenna response; report the model and port conditions, not just an isolated universal threshold. **Total active reflection coefficient (TARC)** for an incident-wave vector **a** and scattering matrix **S** is

\[
\mathrm{TARC}=\sqrt{\frac{(\mathbf S\mathbf a)^\dagger(\mathbf S\mathbf a)}{\mathbf a^\dagger\mathbf a}}.
\]

Sweep relative phase and amplitude across realistic simultaneous-excitation states; the individual active match can vary even when every passive S11 looks acceptable. State whether results are linear or in dB and how inactive ports are terminated. [32] [33]

### Simultaneous-radio budget and verification

For each aggressor-to-victim pair and state, use consistent dBm bandwidths and reference planes. A first-order blocker check is

\[
P_{\mathrm{TX}}-I_{\mathrm{ant}}-A_{\mathrm{path}}\le P_{\mathrm{block,allow}},
\]

where isolation and attenuation are positive dB quantities and the allowed blocker is from the actual victim specification at the aggressor frequency and acceptable desensitization. Separately budget transmitter **noise in the victim band**, harmonics, intermodulation, compression and shared-supply coupling: a carrier-frequency isolation figure alone cannot bound all of them. Wi-Fi and BLE share 2.4 GHz, so packet traffic arbitration and adaptive frequency hopping may be needed in addition to physical isolation; cellular transmitters and other strong emitters can desensitize GNSS, and UWB coexistence depends on the actual channel, spectral density, pulse behavior and receiver. [37] [38] [39] [41]

A pre-LNA filter improves blocker rejection but raises system noise figure. For a passive filter with linear loss L at the reference temperature followed by an LNA with linear noise factor FLNA, **Fsystem = L × FLNA**. For example, **0.8 dB** filter loss before a **1.0 dB**-NF LNA gives approximately **1.8 dB** system NF, before other losses. Place and select filters using the full selectivity, loss and power trade-off, not isolation alone. [40]

Test the assembled product with each victim receiving a defined weak signal while aggressors exercise worst-case transmit power, duty cycle, channel and operating modes; record sensitivity/throughput degradation against the victim-alone baseline. Add cable, hand, enclosure and temperature variants as appropriate. Use **IEEE 149-2021** antenna-measurement practice and the applicable **CTIA OTA methodology** where relevant; neither replaces the product’s own pass criteria or a simultaneous-radio test plan. [42] [43]

## Synthesis

Choose among implementation options on three independent dimensions:

1. **Space and mechanics:** a chip antenna is compact but may consume a large all-layer exclusion region; FPC/LDS can use enclosure area but introduces wall, contact and cable variation; an external antenna eases replacement but adds launch, counterpoise and connector mechanics. Evaluate the *entire* reserved volume, not package footprint alone. [1] [2] [15]
2. **RF performance and robustness:** a simple L or π match is inexpensive when the installed impedance is well behaved; multi-band networks and decouplers add degrees of freedom but also loss and sensitivity. Use the appropriate bandwidth bound, measured impedance, real components and tolerance analysis before committing to a BOM. [17] [64]
3. **Verification and coexistence:** DRC and 3D clearance prevent known geometric errors; 3D EM and calibrated VNA data address transitions and matching; far-field/OTA and concurrent-radio tests address efficiency, correlation and desensitization. None substitutes for the others. [6] [30] [37]

**Recommended release gate:** freeze the antenna-specific library rules and mechanical envelope; verify launch S-parameters on the fabricated stackup; tune the installed antenna with a documented calibration plane; pass band-edge, loss and tolerance targets; then pass radiated and simultaneous-radio tests in the final enclosure. Where a datasheet omits a dimension, contact the supplier or characterize it—do not silently promote a rule of thumb to a sign-off limit.

## References

1. *Part No: UWA.01 Description 6-9GHz UWB Ceramic Substrate Chip Antenna 3.2∗1.6∗0.5(mm) Features: Dimensions: 3.2mm ∗1.6mm ∗ 0.5mm High Efficiency 6-9GHz*. https://www.taoglas.com/datasheets/UWA.01.pdf
2. *Part No: MPA.257.A Description Wi-Fi® Tri-Band 2.4 / 5.8 / 7.125GHz SMD Stamp Metal PIFA Antenna Features: Wi-Fi® Tri Band*. https://www.taoglas.com/datasheets/MPA.257.A.pdf
3. *Johanson Technology 2450AT42E0100001E RF Chip Antenna 2.44 GHz, Above Metal*. https://www.johansontechnology.com/docs/3796/Antenna-2450AT42E0100001E-Rev5.0.pdf
4. *AN-00510 - Implementation Guidelines for the CER Series Antenna*. https://www.te.com/content/dam/te-com/documents/appliances/global/AN-00510%20-%20Implementation%20Guidelines%20for%20the%20CER%20Series%20Antenna.pdf
5. *Selection Guide | Chip Antennas | TDK Product Center*. https://product.tdk.com/en/products/selectionguide/antenna.html
6. *Wideband RF launches: Much more than footprints on PCBs*. https://suddendocs.samtec.com/notesandwhitepapers/samtec-rf-launch-white-paper.pdf
7. *Antenna Application Note - KYOCERA AVX*. https://www.kyocera-avx.com/docs/techinfo/ApplicationNotes/Antenna-AppNotes/AVX-E_AppNote-1001312.pdf
8. *Meteor*. https://www.taoglas.com/datasheets/FW.95.B.SMA.M.pdf
9. *Chip Antenna Layout Tips for BLE, WiFi & Zigbee | Johanson Tech*. https://www.johansontechnology.com/tech-notes/chip-antenna-layout-considerations-for-ble-80211-and-24g-zigbee
10. *Antenna Design Guide*. https://quectel.com/content/uploads/2024/02/Quectel_Antenna_Design_Guide_V3.3-4.pdf
11. *Broad spring finger portfolio and scalability*. https://www.te.com/content/dam/te-com/documents/consumer-devices/global/spring-finger-white-paper.pdf
12. *APPLICATION NOTE FOR PA.22A ANTENNA INTEGRATION*. https://www.taoglas.com/assets/application-notes/PA.22A-Application-Note-APN-11-8-003.B.pdf
13. *How to Install and Use The Siretta ECHO FPC Antenna Range*. https://www.siretta.com/2025/03/how-to-install-and-use-the-siretta-echo-fpc-antenna-range
14. *Zhengi-SRFC015.pdf*. https://www.antenova.com/storage/media/documents/Zhengi-SRFC015.pdf
15. *Laser Direct Structuring (LDS) Technology | KYOCERA AVX*. http://www.kyocera-avx.com/products/antennas/laser-direct-structuring-lds
16. *Guidance on Selecting and Handling Coaxial RF Connectors — Rohde & Schwarz Application Note 1MA99_2e*. https://cdn.rohde-schwarz.com.cn/pws/dl_downloads/dl_application/application_notes/1ma99/1MA99_2E_CoaxConnectorHandling.pdf
17. *Impedance Matching Networks Applied to RF Power Transistors Application Note*. https://www.nxp.com/docs/en/application-note/AN721.pdf
18. *Matching Networks - Berkeley*. https://rfic.eecs.berkeley.edu/courses/ee142/pdf/module7_match.pdf
19. *Design Support Data | Design Tools | Murata Manufacturing Co., Ltd.*. https://www.murata.com/en-global/tool/data
20. *S-parameters for High-frequency Circuit Simulations | Coilcraft*. http://www.coilcraft.com/en-us/resources/application-notes/s-parameters-for-high-frequency-circuit-simulation
21. *S P EQUIVALENT CIRCUIT BASED MODELS FOR RLC C S ... - Modelithics*. https://www.modelithics.com/FreeDownloads/WhitePapers/WhPaper_Equiv_Circuit_Model_Note_Final.pdf
22. *Measuring Self Resonant Frequency | Coilcraft*. http://www.coilcraft.com/en-us/resources/application-notes/measuring-self-resonant-frequency
23. *Mastering antenna impedance measurements - Volume I - Optenni Ltd*. https://optenni.com/mastering-antenna-impedance-measurements-volume-i
24. *De-Embedding and Embedding S-Parameter Networks Using a Vector Network Analyzer*. https://www.keysight.com/content/dam/keysight/en/doc/gate/application-notes/5980-2784.pdf
25. *Match*. https://docs.keysight.com/download/export/pdfexport-20260116-160126-0207-57083/Match_3aa85d3d237e4310a0d9d230e433558d-160126-0207-57084.pdf?contentType=application/pdf
26. *AN91445 Antenna Design and RF Layout Guidelines*. https://www.infineon.com/assets/row/public/documents/cross-divisions/42/infineon-an91445-antenna-design-and-rf-layout-guidelines-applicationnotes-en.pdf
27. *AN629: Si4460/61/63/64/67/68 RF ICs Layout Design Guide*. https://www.silabs.com/documents/public/application-notes/AN629.pdf
28. *An Envelope Correlation Formula for (N, N) MIMO Antenna Arrays Using Input Scattering Parameters, and Including Power Losses - Dama - 2011 - International Journal of Antennas and Propagation - Wiley Online Library*. https://onlinelibrary.wiley.com/resolve/reference/XREF?id=10.1155%2F2011%2F421691
29. *Discrete formulation of envelope correlation coefficient for faster analysis in MIMO antenna systems*. http://www.scielo.org.mx/scielo.php?lng=es&nrm=i.p&pid=S1405-77432022000400104&script=sci_arttext&tlng=en
30. *Correlation in MIMO Antennas*. https://www.mdpi.com/2079-9292/9/4/651
31. *Analysis of the Envelope Correlation Coefficient of MIMO Antennas Connected with Suspended Lines*. https://jees.kr/journal/view.php?doi=10.26866/jees.2020.20.2.83
32. *AP_Mag_Oct_2013_Final.indd*. http://faculty.kfupm.edu.sa/ee/msharawi/APM_Oct2013_MIMO.pdf
33. *Mean effective gain of antennas in a wireless channel*. https://lup.lub.lu.se/search/files/2900395/1599027.pdf
34. *Antenna integration - U-blox*. https://content.u-blox.com/sites/default/files/AntennaIntegration_ApplicationNote_UBX-18070466.pdf
35. *Decoupling Techniques for MIMO Antenna Systems - MIMO Antenna Systems for 5G and Beyond - Wiley Online Library*. https://onlinelibrary.wiley.com/doi/10.1002/9781119932543.ch8
36. *Design and Analysis on Decoupling Techniques for MIMO Wireless Systems in 5G Applications*. https://www.mdpi.com/2076-3417/12/8/3816
37. *(PDF) AN14121 - NXP Semiconductors*. https://www.nxp.com/docs/en/application-note/AN14121.pdf
38. *Coexistence Overview for AW611/IW611*. https://www.nxp.com/docs/en/application-note/AN13375.pdf
39. *GNSS Antennas Application Note*. https://content.u-blox.com/sites/default/files/products/documents/GNSS-Antennas_AppNote_%28UBX-15030289%29.pdf
40. *LNA for GNSS L5 band with N77 to N79 rejection filter*. https://www.infineon.com/assets/row/public/documents/30/42/infineon-lownoiseamplifier-for-gnss-l5-band-applicationnotes-en.pdf
41. *MEASURING MULTI-ANTENNA ISOLATION USING A ...*. https://cdn.rohde-schwarz.com/am/us/downloads_1/common_library_1/brochures_and_datasheets_1/Measuring_Antenna_Isolation_using_a_Multiport_VNA_2020-12.pdf
42. *149-2021 - IEEE Recommended Practice for Antenna Measurements*. https://ieeexplore.ieee.org/document/9714428
43. *CTIA Certification Test Plan*. https://ctiacertification.org/wp-content/uploads/2021/02/CTIA-01.01-Test-Scope-Requirements-Applicability-V6_0_6.pdf
44. *(PDF) RFSW6024 Datasheet - Qorvo*. https://www.qorvo.com/products/r/ra001145
45. *QPF4259*. https://www.qorvo.com/products/r/ra008058
46. *Application note 24 Layout considerations for EPCOS SAW filters 1_1*. https://www.qualcomm.com/content/dam/qcomm-martech/dm-assets/documents/pdf-an24.pdf
47. *CC13xx/CC26xx Hardware Configuration and PCB Design Considerations (Rev. H)*. http://ti.com/lit/swra640
48. *PCBs Layout Guidelines for RF & Mixed-Signal | Analog Devices*. https://www.analog.com/en/resources/technical-articles/pcbs-layout-guidelines-for-rf--mixedsignal.html
49. *IEEE Standard Method for Measuring the Effectiveness of ...*. http://www.flexautomotive.net/EMCFLEXBLOG/file.axd?file=%2FEMCLAB%2FPNG%2FShielding%2FIEEE-299-1997.pdf
50. *Allegro PCB Designer Analog/RF Option Datasheet | Cadence*. https://www.cadence.com/en_US/home/resources/datasheets/allegro-pcb-designer-analog-rf-option-ds.html
51. *Planar Electromagnetic (EM) Simulation in ADS - Chapter 4 PDF Asset Page | Keysight*. https://www.keysight.com/us/en/assets/7018-05192/technical-overviews/5992-1479.pdf
52. *Automating Design Tasks with Scripting | Altium Designer 25 Technical Documentation*. https://www.altium.com/documentation/altium-designer/automating-design-tasks-with-scripting
53. *Working with Object Specific Keepouts on a Board | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/object-specific-keepouts?version=22
54. *PCB Editor | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html
55. *KiCad Command-Line Interface | 10.0 | English | Documentation*. https://docs.kicad.org/10.0/en/cli/cli.html
56. *End Launch Connectors Archives - Southwest Microwave*. http://mpd.southwestmicrowave.com/product-category/end-launch-connectors
57. *MHF® 4 | I-PEX*. https://www.i-pex.com/product/mhf-4
58. *U.FL Series Catalog*. https://www.hirose.com/en/product/series/U.FL/documents?path=%2Fapi%2Fv1%2Fseries%2FU.FL%2Fdocuments%2Fproduct_series_catalog%2Fcontent%3Flang%3DEN
59. *TE Connectivity Connector Catalogue*. https://www.te.com/content/dam/te-com/documents/consumer-devices/global/te-connectivity-connector.pdf
60. *Infineon-AN178_RF_Antenna_Protection1-AN-v01_01-EN*. https://www.infineon.com/assets/row/public/documents/30/42/infineon-an178-rf-antenna-protection1-applicationnotes-en.pdf
61. *ESD Design Strategy for Mobile Devices: Your Tools for SEED (Part 2 of 3) - Qorvo*. http://www.qorvo.com/design-hub/technical-articles/esd-design-strategy-for-mobile-devices-your-tools-for-seed
62. *II Design/Selection/Assembly - we-online.com*. https://www.we-online.com/components/media/o198239v446%20Contact%20Design%20Trilogy%20of%20Connectors%20Chapter%20Extract%20EN%20%28rev1%29.pdf
63. *ieeexplore.ieee.org*. http://ieeexplore.ieee.org/document/6341100
64. *Matching circuit synthesis - Optenni Ltd*. https://optenni.com/overview-of-optenni-lab/features/matching-circuit-synthesis-and-optimization/matching-circuit-synthesis
65. *IEC 60063:2015 | IEC*. https://webstore.iec.ch/en/publication/22011
66. *AN91445 Antenna Design and RF Layout Guidelines*. https://www.infineon.com/dgdl/Infineon-AN91445_Antenna_Design_and_RF_Layout_Guidelines-ApplicationNotes-v09_00-EN.pdf?fileId=8ac78c8c7cdc391c017d073e054f6227
67. *powergain - Calculate power gain from two-port S-parameters - MATLAB*. https://www.mathworks.com/help/rf/ref/powergain.html
68. *Placement Rule Types | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb-placement-rules?version=22
69. *Working with 3D Bodies | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/pcb/3d-bodies
70. *370-2020 - IEEE Standard for Electrical Characterization of ...*. https://ieeexplore.ieee.org/document/9316329
71. *IEEE Std 370™-2020, IEEE Standard for Electrical Characterization of Printed Circuit Board and Related Interconnects at Frequencies up to 50 GHz*. https://www.elecenghub.com/NewSamples/IEEE/149366437/IEEE-370-2020-2.pdf
