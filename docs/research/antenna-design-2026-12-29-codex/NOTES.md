# Installed antenna design for HyperRoute

29 December 2026 · Research and candidate work only · [Ranked proposals](proposed_plan_items.json)

**Build one antenna workflow around the installed assembly.** Its two entry points are editable copper
and a purchased or externally mounted radiator. Both need the same feed plane, return, host, matching
population, frequency windows and evidence. A 13.56 MHz loop takes a coupled-circuit path. A transmitting
far-field design needs a complete radiating model before the software can predict gain. A part with
only measured impedance can still be matched on the measured host.

**First demonstration.** Make a 2.4 GHz printed inverted F and a chip on different variants of one
host. Start with a verified schematic and empty matching sites. Place the required ground, feed,
shorts and keepouts, route other nets, refill twice and reopen the board. Compare both variants
at the antenna plane and radio plane. Tune with measured models, then replay a case change.
The printed example must reach a calibrated full-wave comparison. Deliberately give the chip only
a one-port file. Its matching result should survive and its gain must stay unknown. Repeat with a
qualified host-specific pattern and a displaced cable. This tests the central design decision
without waiting for a component library covering every band.

## Baseline and scope

The branch starts at `9f5214c32466672582064fc78fe53c24151950f3` (merge train 27, 641 items).
I checked all 700 consecutive item rows and searched the section text of the separate, read-only
merge train 28 plan snapshot at `b9c05e559b898a3188d5c43fa00d7181f26948de`,
Git blob `cc82b43e4ac13a67c1138de6a0b6b3107b7d94eb`, SHA-256
`780eb77ef1f0249b624b37c26fcdfbbbbda5e9bae5bb91ea5cf4a91f680fb927`.
Items 642 to 647 are done there. Items 648 to 700 are reserved work there even when absent here.
This study allocates no item numbers and changes neither plan nor status.

### What to reuse and what remains

The table groups the overlaps that affect the design. Ranks refer to this study alone.

| Existing items | Already implemented or reserved | Remaining antenna work |
|---|---|---|
| 42, 46, 49, 56, 65, 68, 186, 302, 332, 345, 365, 448, 509, 597 | Placement, native board, constraints, fills, clearance and connectivity | Protect a part-specific radiator plus its ground and empty volume through all edits (2). |
| 400, 401, 443, 456, 457, 481, 514, 602, 612 | Symbols, footprints, local evidence, enclosure, cable, package and fold checks | Bind contacts, actual metal paths and radiating states to the purchased assembly (4). |
| 71, 140, 338, 340, 341, 367, 403, 515, 537 | Impedance, returns, coupling, discontinuity extraction and reference-layout audit | Generate sites and radiators, prove connector-specific transitions and audit loaded front ends (2–4, 9, 13). |
| 538–542, 545, 546 | Contact-preserving meshes, Yee updates, one-port loss, coupon uncertainty, terminated matrices, TDR, probes, Smith coordinates and kernel work | Retain the same field engine and add assembly ports, fixture removal and common phase (5–7). No new kernel project. |
| 543, 544 | Closed-surface radiation with power checks, matching derivatives and a bounded parallel-RC Bode–Fano test | Preserve complex polarization and synthesize feasible populations (6, 8). Reuse both checks. |
| 404, 478, 479, 507, 513, 555, 664 | Circuit simulation, sweeps, network and distortion analyses, corners, E-series tuner, rail models and planned statistical yield | Move the measured plane, connect full RF part networks and score delivered power across states (7–8). |
| 558, 559 | Versioned local cutouts and mesh, passivity and refinement checks | Whole assembly, supported geometry and radiation-specific convergence (5–6). |
| 560, 561 | Live-qualified local FEM and FDTD adapters for line and pad examples | Request and qualify angular fields on installed radiators (6). |
| 307, 562, 563 | Loop inductance, quasi-static R/L/K and current density, passive multiport circuit fits | Coupled reader/tag tuning (10). Keep circuit fits separate from radiation. |
| 564, 565, 566 | Switching stresses, regime and cost estimates, verification matrix and bench plans | Budget by assembly state and record which antenna claims each test supports (1, 11, 16–17). |
| 567, 568, 609, 611 | Pad cutouts, validation fixtures, backdrill, via grids and fences, eight editable planar primitives and EM ports | Create radiators, genuine coax transitions and radiation fixtures (3, 5–6, 9, 14). |
| 642–647 | Typed prompt input, verified schematic/BOM, board placement, routing and refill, studio and plugin, live qualification | Add an explicit reviewed antenna request to these paths (1). |
| 650, 653, 654, 661, 668 | Planned dispersive stackup, document extraction, constraint editor, differential via optimization and specialty substrates | Consume these results when available. A coax mating face and radiator are distinct problems. |
| 406, 667 | Board EMC screening and planned switching-source, cable, LISN and detector fixture | Intentional transmitter evidence, active OTA and exposure screens (16–17). |
| 669, 670, 673, 689, 691–694 | Planned package, enclosure, fold, multi-board, harness, shield and mechanical work | Reuse their geometry and bonds. Add material-aware electromagnetic states, wire references and loading (4, 11, 15). |

### The interfaces that constrain the design

- [The feed request](../../../include/kr/antenna_feed_audit.hpp) and [its implementation](../../../src/antenna_feed_audit.cpp)
  take a local pad frame, side, revision, mm or µm, signed edge offset, required ground and forbidden
  rectangles per layer. Back placement reflects local X and reverses layers before rotation.
  The ordered path expects fitted two-pad series parts. Branches and layer transitions are incomplete.
  Coplanar ground in the return margin precludes the bare outer microstrip comparison at 12 and 24 cells.
  Reuse the layout checks and supported straight spans. A pi shunt, differential feed or grounded
  coplanar waveguide needs its own port graph and field check. Never turn an incomplete audit into a pass.
- [RF copper](../../../include/kr/rf_copper.hpp) and the [architecture](../../ARCHITECTURE.md)
  already give copy-based previews, checked via stitching and fences, junction, open stub, miter,
  linear and shaped tapers, coupled section, branch line and divider. Preserve `RfPort::em` at reload.
  The cutout accepts restricted custom polygon pads and terminals on filled planes. Both external
  adapters require axis-aligned undrilled launch pads on a common axis and handle a narrower set of
  pad shapes. A point-on-fill return or a custom polygon can export and still fail conversion.
  A clipped rectangular dielectric extent can also replace a real board edge. Test that seam first.
- [The FDTD adapter](../../../tools/em3d_openems.py) uses `PML_4` on six faces, PEC, a single
  conductivity fit, 50 ohm lumped ports, decay checks and peak input impedance refinement.
  [The FEM adapter](../../../tools/em3d_palace.py) uses PEC, first-order `Absorbing` and lumped
  ports in driven mode. Its driven refinement target samples transmission at the last frequency.
  Neither adapter requests a far-field pattern. Their existing live tests establish their stated
  coupon scope. A pass there cannot qualify an antenna beam or an efficiency.
- [The native radiation code](../../../src/fdtd_radiation.cpp) already forms complex transverse
  components under `exp(+jwt)` but reduces them to intensity. [Its public samples](../../../include/kr/fdtd_radiation.hpp)
  retain angles, intensity, directivity and conditional realized gain. The caller supplies losses.
  Preserve both complex values before reduction, restore the documented omitted common factor
  for absolute fields and preserve relative phase across drives. Do not reconstruct phase from intensity.
- [Coupon comparisons](../../../include/kr/fdtd_uncertainty.hpp) retain raw VNA data and a
  `fixture_removed` declaration. This does not invert an actual fixture.
  [Matching](../../../include/kr/fdtd_matching.hpp) checks first-order passive changes with paired
  solves and restricts its integral bound to a parallel RC and passive lossless network.
  It cannot select a topology, a real inventory or a robust multiband population.

## Architecture and decisions

1. **Declare intent once.** Add a versioned `AntennaIntent` record referenced by the schematic,
   board and assembly variant. Include windows in Hz, channel edges, polarization and angular mask,
   allowed volume, required return, balanced or single-ended feed, source impedance, power,
   allowed populations and a limit and uncertainty for each requested observable. In train 28,
   `tools/prompt_spec.py` recognizes RF for engineering review. Its closed `kr_board_spec_v1`
   schema has no radiator block. Version the schema, preserve old inputs, and retain the RF review.
   Show assumptions, missing evidence and refusals in the existing preview. A prompt never supplies
   an invented part, measurement, clearance or regulatory limit.
2. **Stage a board change.** Bind source revision, page and drawing coordinates to real pin roles.
   Use a local frame and transform once into the native board. Keep exact net ownership, intentional
   shorts via explicit approved connectivity, overhang, mechanical-only pads and per-layer permissions.
   Generate a locked radiator or place a verified discrete assembly, with feed, return vias and
   populated or unpopulated matching sites. Preserve required ground as carefully as empty space.
   Refill, re-read actual polygons, check opens, ERC, DRC and parity, then commit one undoable change.
   A refusal leaves the original intact. Keep all solve and search work outside default routing.
3. **Separate the planes.** Track radio output, matching input, antenna terminal and measurement
   connector as distinct reference planes. Assign each land, trace, return, cable and loss once.
   Derive a local cutout for launch work and an `AntennaScene` for radiation. The latter references
   the board bytes, full finite substrate and copper, installed solids, contacts, lossy materials,
   host pose, port modes and omitted objects. Use integer nm at the board boundary and SI for physics.
   Convert board Y and depth to a declared right-handed field frame. Test mirrored handedness.
4. **Select a supported model.** Use a coupled loop model, a measured network, a thin-wire
   reference or a complete field solve according to the observable. Check the backend version,
   supported geometry, material band, loss representation, ports and budget before meshing.
   Use explicit calibrated stacks where available. Require item 650 for general dispersive sweeps.
   Carry unsupported phenomena as unknown. Do not turn a sealed chip's one-port data into a fictitious
   dielectric block. An imported chamber pattern applies only to its recorded assembly and drive.
5. **Return evidence per observable.** Save inputs, raw outputs, source rights, coordinate and phase
   conventions, version, limits and tool hashes. Distinguish geometry checked, analytic estimate,
   numerical convergence, calibrated prediction and measured hardware. A missing solver is unavailable.
   A failed balance, exhausted budget or overlapping intervals leaves the claim unresolved. Hash
   board, fills, material model, state, loads, calibration plane, firmware mode, pose and solver options.
   A changed case invalidates installed results even when the board hash is unchanged. A new lumped
   population may reuse fields only when unchanged linear port boundaries and valid load recombination
   can be proved. Re-solve if pads, return currents or metal geometry change.

## Band and topology decisions

The matrix describes candidate capabilities. A seed is a starting dimension. A measured reference
retains its published host, uncertainty and test method. Require a calibrated full-wave model for
a new far-field prediction in every row. Report direct measurements separately. The cited report
numbers refer to the unedited [printed study](REPORT-01.md), [assembly study](REPORT-02.md)
and [verification study](REPORT-03.md).

| Application | PCB path | Discrete path | Starting model and required benchmark |
|---|---|---|---|
| 13.56 MHz NFC/RFID | Planar spiral, crossover, trace, gap and ferrite options | Purchased loop or flexible coil with specified backing | Lumped coupled circuits while electrically small and below self-resonance. Compare measured L, AC resistance, loaded Q, modulation and transfer over offset and tilt. Escalate distributed effects. |
| 433 / 868 / 915 MHz | Meandered monopole or inverted F with a trim section | Helix, spring or external whip | Quarter-wave free-space scales are 173.1 / 86.3 / 81.9 mm. Fit the short and counterpoise explicitly. Reproduce the two trim variants below and check narrow bandwidth and efficiency on a 433 MHz host (01 refs 2, 3, 16). |
| GNSS L1 / L2 / L5 | Perturbed or quadrature patch, folded helix | Ceramic patch, helix, chip or active antenna | 1575.42 / 1227.60 / 1176.45 MHz. Start with two orthogonal modes. Verify RHCP/LHCP, axial ratio and sky coverage at each frequency on the installed ground (01 refs 6–7). Keep LNA gain and noise separate. |
| 2.4 GHz BLE / Wi-Fi | IFA, MIFA, PIFA, monopole, balanced dipole or ground slot | Chip, stamped plate, adhesive flex | Check feed and short positions, height, balun and cable common mode. Replay the dimensioned IFA and opposing chip ground rules below. Compare calibrated cuts and efficiency. |
| 2.4 / 5 / 6 GHz Wi-Fi | Separate branches, coupled slot or multiresonant plate | Multiband stamped or flexible element | Fit each regional window with the same available population. Reproduce a dual-band control that fails 6 GHz. Compare the host and branches of 01 ref 8 and 02 ref 4. |
| 3.1–10.6 GHz UWB | Wide monopole, tapered Vivaldi slot or bow-tie | Band-qualified chip or external broadband antenna | Optimize taper, aperture and balance. Check pattern and phase through a calibrated antenna pair across the band, including pulse distortion (01 refs 10–12). A 6–9 GHz part leaves gaps. |
| Cellular / FR1 design range 698–3800 MHz | Chassis-coupled branches, slotted plate, switched tuning | Chassis spring, flex, housing trace or cable-fed antenna | Use actual operating windows. The example in 01 ref 9 spans separate 698–960, 1710–2690 and 3300–4200 MHz intervals. Test holes, grip states, efficiency and isolation. |
| 24 / 60 / 77 GHz | Inset patch, feed network and finite scanned array | Packaged array, external aperture or module behind a radome | Rebuild transitions and active feeds separately per band. Compare single element, coherent pair and finite-array scan, then measure fabricated units (01 refs 13–15, 21–22). Require tolerance and loss models. |

For a thin rectangular patch in its fundamental mode, start with
`W = c/(2f) sqrt(2/(Er+1))`, `Eeff ≈ (Er+1)/2 + (Er−1)/(2 sqrt(1+12h/W))`,
`ΔL/h ≈ 0.412 (Eeff+0.3)(W/h+0.264) / ((Eeff−0.258)(W/h+0.8))` and
`L ≈ c/(2f sqrt(Eeff)) − 2ΔL`. The inset estimate
`Rin ≈ Redge cos²(πy/L)` needs a known positive edge resistance and a reachable target.
These quasi-static estimates ignore notch loading, multimode behavior and finite-edge coupling.
Use actual finished height, dispersion, mask, loss tangent, copper roughness and tolerance bounds
for refinement. At 77 GHz even a free-space quarter wave is only 0.973 mm. Never scale the mating
face, via drill, pitch rules, adhesives, ground size or solder geometry by a frequency ratio.

### Primary sources checked against the reports

- [NXP AN13219, sections 2.1 and 4.1.2.2.1](https://www.nxp.com/docs/en/application-note/AN13219.pdf)
  gives 1.52 µH and 1.37 Ω measured on the 40 mm square reader example, against 1.46 µH and 1.45 Ω
  calculated. Recalculation with `ω = 2πf` gives `1/(ω²L) = 90.631 pF` and `ωL/R = 94.53`.
  That capacitance includes all effective parasitics. Refer tag and reader loads to the same plane
  before computing loaded Q. Use `M = k sqrt(L1 L2)` and the reflected impedance `(ωM)²/Z2`
  for a series secondary loop. Measure against a real counterpart, including ferrite and metal.
- [TI SWRA228C, figure 2 and table 1](https://www.ti.com/lit/an/swra228c/swra228c.pdf)
  gives 43 × 20 mm radiator space with 31 × 45 mm effective ground. The table shows L6 at 17 mm
  but the accompanying tuning text calls for about 9 mm at 868 MHz and 1 mm at 915 MHz for that
  ground. Preserve stock and trimmed dimensions separately. [SWRU120D](https://www.ti.com/lit/an/swru120d/swru120d.pdf)
  specifies 25.7 × 7.5 mm excluding ground for the 2.4 GHz IFA. It warns about housing, battery
  and ground changes. Its reported gain applies to that reference only.
- [Taoglas UWA.01, sections 4.6–4.8](https://www.taoglas.com/datasheets/UWA.01.pdf) specifies
  a 7.5 × 6 mm exclusion on all layers below, long-edge center placement and recommended minimum
  80 × 40 mm ground. [Johanson 2450AT42E0100001E, revision 5](https://www.johansontechnology.com/docs/3796/Antenna-2450AT42E0100001E-Rev5.0.pdf)
  shows bottom metal directly under the marked area on its rectangular evaluation board. Test both
  polarities of this rule. Keep advisory reference dimensions distinct from mandatory drawing limits.
- Treat the SMA, RP-SMA, SMP, U.FL and I-PEX MHF4 drawings in 02 refs 12–21 as separate cases.
  Require the exact drawing and orientation before generating pads. Record shell contact, solder
  and mask restrictions, board edge, detent or mating stack, launch thickness and access for removal.
  Fit CPWG taper, gap, antipads and return vias within those limits. Measure back-to-back launches
  with at least two line lengths. A cable two-port models conducted loss. Common-mode shield
  radiation needs actual cable geometry or an installed measurement.
- [Coilcraft's model notes](https://www.coilcraft.com/en-us/resources/application-notes/s-parameters-for-high-frequency-circuit-simulation/)
  warn about board parasitics and small-signal limits. [TDK's measurement conditions](https://product.tdk.com/system/files/dam/tvcl/readme_spara_en_v20160516.pdf)
  include the land pattern in the described measurement and identify converted models. Read each
  file's own documentation, including Murata or other libraries. Never apply a manufacturer-wide
  de-embedding assumption. Keep data local unless redistribution rights are clear.

### Matching experiment

Preserve raw `.s1p` and `.s2p` bytes, reference resistance, frequency units, complex encoding,
port order, calibration standards, cable pose, bias, temperature and repeat bounds. Use one-port
SOL or an appropriate two-port calibration such as SOLT or TRL. For a known two-port fixture
viewed at port 1, set `d = Γmeas − S11`. Then `Γload = d/(S12 S21 + S22 d)` at port 2 for
consistent reference waves. Refuse noise-dominated or ill-conditioned bins. Re-embed to check the
inverse and verify on an independent known load. A port extension removes a known delay only
under its stated line assumptions.

Convert `Z = Z0 (1+Γ)/(1−Γ)` for a real positive reference. Enumerate both L orientations and
signs, then feasible pi and T combinations and switched states. Use series impedance and shunt
admittance transformations to plot the Smith trajectory. Quantize to actual available packages
and nearby E-series values. Include DNP lands, real jumpers, return inductance, finite Q, self-
resonance, bias and rated power. Connect complete measured networks where provided. Never add
an extra Q loss on top of a lossy model. Optimize worst-window reflection subject to delivered
power, loss, tolerance, fitted sites and availability. Keep all feasible tradeoffs and report
an empty set if none meet the limits.

I independently recalculated the synthetic control in 02. At 1 GHz, 25 − j25 Ω behind a series
7.95775 nH and a source-side shunt 3.18310 pF transforms to 50 Ω. Quantizing to 8.2 nH and 3.3 pF
with assumed series Q of 50 and 100 gives 52.1413 − j4.1796 Ω. Of 1 W incident, 0.002110 W reflects,
0.947960 W reaches the load, and 0.039073 W and 0.010857 W heat the inductor and capacitor.
These numbers check circuit arithmetic. A matched 10 dB attenuator terminated in an open shows
20 dB return loss while dissipating 99% of incident power. Neither test establishes radiation.

## Verification sequence

**Solver choice.** Use the native CPU result as an independent reference within its modeled scope.
For broad sweeps, extend the local FDTD job with a recording surface before the solve and request
complex fields over the whole sphere. The [openEMS 0.37 patch example](https://github.com/thliebig/openEMS/blob/v0.37.0/python/Tutorials/Simple_Patch_Antenna.py)
uses Mur and two cuts. Change both for a PML and full-sphere comparison. Keep the
[NF2FF outputs](https://docs.openems.de/en/latest/concepts/nf2ff.html), phase center and
radius. Place the closed surface in homogeneous air around all scatterers and outside absorbing
cells. A cable crossing the surface invalidates this construction.

For independent FEM checks at selected frequencies, [Palace 0.20's boundary guide](https://github.com/awslabs/palace/blob/v0.20.0/docs/src/guide/boundaries.md)
explicitly says PML is unimplemented. Its [far-field guide](https://github.com/awslabs/palace/blob/v0.20.0/docs/src/features/farfield.md)
mentions PML in describing surfaces. Use the documented absorbing boundary and supported
closed exterior surface on this tag. Import `farfield-rE.csv` as complex radius-scaled vectors,
including the common phase convention. Check the [port normalization](https://github.com/awslabs/palace/blob/v0.20.0/CHANGELOG.md).
One watt incident does not imply one watt accepted. Verify against an independent port-power integral.
For slender wires, the optional NEC2 method of moments gives an independent segmented dipole, whip
or helix control (03 refs 13, 15). Sweep segment length and radius validity. Reject an unknown
counterpoise, general dielectric body or packaged antenna in the wire model.

**Convergence.** Freeze all geometry, materials, launch, limits and solve budget first. Check actual
mesh contacts, smallest gaps, dielectric interfaces, loss and port modes. Run coarse, medium and fine,
then change box, grid offset, absorber, decay time or FEM tolerance, integration surface and angular
grid separately. Resolve band edges, resonances and nulls with additional samples. Reuse item 541's
1% resonance and 0.02 complex reflection limits and item 543's 5% flux and power residual limits.
Require the ideal half-wave dipole to approach 2.15 dBi directivity within 0.3 dB, a short dipole
axial null, shield suppression and under 3% power change on a valid surface move. As proposed
engineering gates, require successive changes under 0.5 dB peak gain and two efficiency percentage
points, with tighter limits where margins require. Keep absolute bounds at nulls. A converged but
uncalibrated result remains diagnostic. Publish predicted gain only with a validated full-wave
model class, complete loss and drive accounting and an in-scope calibrated reference.

**Independent validation.** Split fixture tuning from held-out comparison. At each band edge and
center, measure repeated VNA captures and calibrated dual-polarization chamber sweeps on the same
assembly. Record cable route, connector torque, temperature, chamber alignment, uncertainty and
all missing angular regions. Keep numerical, process, material and measurement bounds separate.
Report 03 ref 9's aperture-coupled patch (about 4.583 GHz measured resonance) is a reconstruction
lead. Its incomplete geometry and uncertainties preclude an exact regression oracle. Ref 10's
28 GHz phantom dataset can test import and integration. It lacks the antenna geometry for a fresh
solve, and measured feed losses remain. No reference here grants redistribution rights.

### Metric contract

| Quantity | Calculation and guard |
|---|---|
| Match | For a passive one-port use `20 log10(abs(Γ))` for reflection in dB, its negative for return loss and `(1+abs(Γ))/(1−abs(Γ))` for VSWR below unit magnitude. Return contiguous threshold intervals with edge uncertainty. Never fill gaps between samples without a resolution bound. |
| Energy | With power waves `b = Sa`, net entering power is `aᴴa − bᴴb`. For one matched-reference drive this subtracts power sent to every other terminated port. Keep external terminations outside that same accounting boundary. |
| Radiation | For peak phasors in air, `U = (abs(rEθ)² + abs(rEφ)²)/(2η₀)`. Integrate in solid angle, using sine weighting and no duplicated seam. Compare independently with outward flux and accepted power less modeled losses. |
| Gain and efficiency | Divide `4πU` by radiated, accepted or incident power to obtain directivity, gain or realized gain respectively. Divide radiated power by accepted or incident power for radiation or total efficiency. Withhold unresolved denominators. Export both 2D cuts and 3D samples with units. |
| Polarization | In the outward right-handed spherical basis with `exp(+jwt)`, use `(Eθ + jEφ)/sqrt(2)` for the RHCP component and the opposite sign for LHCP. Test `(1,−j)`, its conjugate and a mirror. For circular magnitudes A and B, axial ratio is `(A+B)/abs(A−B)`. Linear tends to infinity and a null is undefined. |
| Diversity | Obtain embedded fields per port, others terminated as declared. For isotropic unpolarized incidence use squared magnitude of their integrated complex inner product divided by both integrated norms for ECC. Use the declared angular and polarization covariance otherwise. MEG integrates polarization-resolved realized gains against normalized incident powers. Reject zero norms and missing phase. Lossy S-only ECC is unsuitable for sign-off. |
| Scan and blocking | Recombine coherent embedded fields at the same origin, or re-solve for changed loads. Active reflection is `bᵢ/aᵢ` only for driven elements. Check S21 and its floor per switch state. Evaluate off-port loads, balun imbalance, diplexer, filter, shield bonds and receiver limits at the actual blocker frequency. Confirm desense with the operating receiver. |

### Installed performance and pre-compliance

Use measured material bands, wall thickness, seams and screw bonds. Compare bare, closed, battery
and display states, cable routing, head, hand and combined poses. Pair meshes where possible and
change one condition at a time before testing combined extremes. Rank only separated intervals.
For local tissue absorption use `σeff abs(Epeak)²/(2ρ)` or the equivalent RMS form. Require
density, loss, pose, drive, spatial convergence, validated mass averaging and peak search.
Select the applicable power-density procedure where required. No product safety finding follows.

At a common plane, directional EIRP is incident power times realized gain, or accepted power times
gain. Apply mismatch and cable attenuation once. A linear antenna solve generates no transmitter
harmonics. Require source spectra, load, modulation, duty cycle, measurement bandwidth and detector,
then solve each frequency with supported materials and all relevant paths. Missing data yields
unknown risk. TRP is the spherical average of linear, dual-polarization summed EIRP. TIS requires
an active receiver threshold by angle and polarization and the test program's integration method.

Check [47 CFR 15.204(c)](https://www.ecfr.gov/current/title-47/chapter-I/subchapter-A/part-15/subpart-C/section-15.204)
and the actual US module grant for type, patterns, gain, host and exposure conditions.
A lower-gain different type still needs review. For Canada check the approved types and maximum
gain against [RSS-Gen](https://ised-isde.canada.ca/site/spectrum-management-telecommunications/en/devices-and-equipment/radio-equipment-standards/radio-standards-specifications-rss/rss-gen-general-requirements-compliance-radio-apparatus),
the applicable band standard and RSS-102. For CE marking check the
[Radio Equipment Directive](https://eur-lex.europa.eu/eli/dir/2014/53/2026-05-30/eng), applicable
harmonised standards and dates. Do not hardcode a general gain ceiling, band entitlement or exposure
limit. Export the unresolved configurations and calibrated test plan to a qualified laboratory.
The tool cannot issue certification or a declaration of conformity.

## Ranked candidates

Array order in [the proposal file](proposed_plan_items.json) is the rank. Each entry gives
scope, tests, a completion check and a reason to stop. Dependencies in that file are existing
plan numbers only. The sequence below shows how the proposals fit together.

| Rank | Priority | Candidate | Decisive test or reason to stop |
|---|---|---|---|
| 1 | P0 | Antenna intent and provenance | Manual and prompted variants agree. A host edit invalidates stale evidence. |
| 2 | P0 | Placement with required ground and empty volume | Opposite copper rules survive mirroring and refill. |
| 3 | P0 | Printed radiator generators | Correct trimmed path, authorized short and slot survive reload. |
| 4 | P0 | Discrete installed assemblies | Contacts and cables resolve. A port-only part cannot acquire gain. |
| 5 | P0 | Full radiating scene and physical ports | Both assembly types survive a live geometry and port round trip without clipping. |
| 6 | P0 | Complex polarized radiation | Close both power balances and recover handedness before reporting gain. |
| 7 | P0 | Measured plane transfer | Re-embed the recovered load and reject ill-conditioned fixtures. |
| 8 | P0 | Real-part network synthesis | Reproduce the finite-Q power split and reject the lossy pad. |
| 9 | P1 | Coax launch generation | Compare the same reference plane on two coupon lengths. |
| 10 | P1 | Coupled reader and tag tuning | Verify loaded bandwidth and alignment with a real counterpart. |
| 11 | P1 | Installed detuning | Distinguish a grip change from repositioning uncertainty. |
| 12 | P1 | Multiband and pulse optimization | Detect hidden band failures and suppress delay at a null. |
| 13 | P1 | MIMO and coexistence | Recover ECC 0 and 1 controls and the 5 dB blocker deficit. |
| 14 | P2 | Finite patch array synthesis and scan | Check a coherent sum against a simultaneous solve. |
| 15 | P2 | Segmented-wire reference | Match ideal dipole and monopole controls or drop the adapter. |
| 16 | P2 | Transmitter and OTA evidence | Detect unauthorized substitutions and absent source or receiver evidence. |
| 17 | P2 | Phantom exposure screen | Bound peak and mass averaging before reporting an averaged exposure. |

Build 1 then 2, with 3 and 4 as independent producers for 5 and 6. The measurement path 7 to 8
can start from existing captures while the field work proceeds. Use 9 with 4 and 5, and 10 as a
separate magnetic branch. Use 6 and 8 for 11–14. Rank 15 is an optional cross-check. Ranks 16
and 17 consume qualified state-specific evidence. Ranking concerns implementation order only.
Assess applicable regulatory and exposure obligations when the requirements are first written.

## Research record

Parallel CLI 1.1.0 ran three independent text jobs with `research run --processor ultra --text`
and file input. The archive preserves the exact submitted prompt bytes and completed Markdown
files with CRLF converted to LF. SHA-256 covers the archived bytes. The reports are external
research, including their references and any errors. The primary checks and recalculations above
cover selected claims only. No electromagnetic solve, prototype, VNA, chamber or compliance test
was performed for this study.

### Printed antennas and bands

Run `trun_a9856c0370424028bff273d535a7ba68`.

- [Prompt 01](PROMPT-01.txt) SHA-256 `47d80872c9cb76fed95ebfe93cec5ccc46002c3ca66cbf771ed8c8aff2f0f1eb`
- [Report 01](REPORT-01.md) SHA-256 `35dddea48e822f2a50e46dff618dddf76a5583f7053921124f8c23443a56b88d`

### Discrete antennas and matching

Run `trun_a9856c0370424028801b8ba43033eb64`.

- [Prompt 02](PROMPT-02.txt) SHA-256 `223f40f17e9888ed1b7bd14e98887016d98f5a481f6f971caf07698a67ec8ff8`
- [Report 02](REPORT-02.md) SHA-256 `3d1cfe2ed0488a44c7d3d7a8fc9b19cd12d3aabd149cb9c510d1c5bc41376dfe`

### Installed radiation and pre-compliance

Run `trun_a9856c0370424028a26ea6c0c0ac2e58`.

- [Prompt 03](PROMPT-03.txt) SHA-256 `f1c4cc85d90584fb27536912dada4df763dc27a7fe866e03eeba181a17d7b507`
- [Report 03](REPORT-03.md) SHA-256 `057c6e0964d959e0679ae8f0d1d1185af04f1294acc7f62536880c132e8af14b`
