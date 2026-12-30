# End-to-End Antenna Design, Placement, Matching, and Full-Wave Verification Architecture for HyperRoute

**Date:** 2026-12-29
**Codebase baseline audited:** `origin/merge-train-27` (`9f5214c32466672582064fc78fe53c24151950f3`, [ARCHITECTURE.md](../../ARCHITECTURE.md))
**Plan baseline audited (read-only):** 700-item `docs/PLAN.md` (`merge-train-28`, items `1`–`700`, including Phase BM `537`–`546`, Phase BQ `558`–`568`, Phase BW `611`, Phase BZ `642`–`647`, and Round 2 items `650`, `661`, `664`, `667`, `668`, `694`).

## 1. Research Provenance (Parallel CLI `ultra`) & Direct Source Verification

Three independent, neutral Parallel CLI `ultra` deep-research runs were executed on 2026-12-29 (zero project or author references in prompts), covering PCB antennas across frequency bands, discrete non-PCB antennas and matching/coexistence, and offline full-wave antenna solvers, environmental detuning, and regulatory pre-checks.

| Run | Focus Area | Parallel Run ID | Verbatim Prompt (LF, SHA-256) | Verbatim Report (LF, SHA-256) |
|---|---|---|---|---|
| **Run 1** | PCB Antenna Topologies, Parametric Synthesis & Frequency-Band Design Rules (`13.56 MHz` to `81 GHz`) | [`trun_a9856c03704240289e5dce55f4fb72ab`](https://platform.parallel.ai/play/deep-research/trun_a9856c03704240289e5dce55f4fb72ab) | [PROMPT-01.txt](PROMPT-01.txt) (`5,376` B, `31edc560f8b1aa24703a8b9e91f96db545a8bd7094a91e550fc32701444692bc`) | [REPORT-01.md](REPORT-01.md) (`43,354` B, `864bb0fbfe4827cfee0846020d2632cce97a2fe42ebf9558765de51b38288300`) |
| **Run 2** | Discrete (Non-PCB) Antennas, Launch Transitions, Lumped Matching Networks, RF Front-End & MIMO Coexistence | [`trun_a9856c0370424028beb521399db52d10`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028beb521399db52d10) | [PROMPT-02.txt](PROMPT-02.txt) (`5,382` B, `8fb392038bed6bc86f2a651f8170f7dc471038684fe70f1ab45ffc67c7f1249f`) | [REPORT-02.md](REPORT-02.md) (`42,771` B, `a7567631a9e245be13a3a7fb4bd0947b78b7f0b1a4cb378cc1fb7aee2f1a923b`) |
| **Run 3** | Offline Full-Wave Antenna Solvers (`openEMS`, `Palace`, `NEC-2`), Radiation Metrics, Enclosure/Body Detuning & Regulatory Pre-Checks | [`trun_a9856c0370424028aaa8c6f5014937a4`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028aaa8c6f5014937a4) | [PROMPT-03.txt](PROMPT-03.txt) (`5,695` B, `b9e951a87ab917a12cc7af435a3c208b86a1403de77549384b3c733a73a1430e`) | [REPORT-03.md](REPORT-03.md) (`46,392` B, `9c296b1a662716f918a93cd7b05aecde2b423a1b732629ed638908932f0559a4`) |

### Direct Codebase Audit Against HyperRoute's Current RF/EM Stack

Every architectural gap below was audited directly against HyperRoute's source files before proposing new items:

1. **Item 537 (`include/kr/antenna_feed_audit.hpp`, `src/antenna_feed_audit.cpp`) — Read-only bare microstrip & single-pad keepout audit:**
   - Explicitly states: `Read-only layout and uniform, bare microstrip checks. No radiation or gain model.`
   - Requires a manually supplied `AntennaLayoutRule` (rectangles relative to one antenna pad + one straight `board_edge` parallel to local X).
   - `Audit::run()` only walks fitted **two-pad series** matching components (`fp->pads.size() != 2`) and refuses shunt components of L/Pi/T networks, differential RFIC feeds, baluns, RF switches, diplexers, and SAW filters.
   - `Audit::section()` explicitly refuses coplanar ground within `return_margin` (cannot check CPWG!) and refuses stripline or bent/tapered launches.
2. **Item 611 (`include/kr/rf_copper.hpp`, `src/rf_primitive.cpp`) — Parametric stitching, track fences & 8 transmission-line passives:**
   - Generates editable KiCad 10 custom-pad footprints (`kr_rf_primitive`) for `Junction`, `OpenStub`, `Miter`, `Linear`, `Klopfenstein`, `EdgeCoupled`, `BranchLine`, and `Wilkinson`, plus `stitch_grid()` and `fence_tracks()`.
   - Strictly requires a continuous adjacent reference layer directly under the entire primitive (`substrate()`), uses scalar quasi-static `microstrip_effective_er()`, and includes **zero PCB antenna topologies**, **zero all-layer keepout or ground-slot generators**, and **zero coaxial connector launch / antipad transitions**.
3. **Items 538–545 (`include/kr/field_mesh.hpp`, `include/kr/fdtd_cpu.hpp`, `include/kr/fdtd_port.hpp`, `include/kr/fdtd_radiation.hpp`, `src/fdtd_radiation.cpp`, `include/kr/fdtd_matching.hpp`, `src/fdtd_matching.cpp`) — Native FDTD core:**
   - `FieldBody` (`field_mesh.hpp`) supports lossless axis-aligned boxes (`epsilon_r` only — no conductivity `sigma`, no curved/STL/STEP enclosures, batteries, cables, or lossy tissue phantoms).
   - `FdtdHuygens` (`fdtd_radiation.cpp`, item 543) computes scalar radiation intensity (`std::norm(et) + std::norm(ep)`), directivity, efficiency, and realized gain with a strict 5% power-balance gate, **but discards complex `(E_theta, E_phi)` phasors**, so it cannot compute Ludwig-3 co/cross-pol, RHCP/LHCP gain, GNSS Axial Ratio (`AR`), far-field MIMO `ECC`, `MEG`, or UWB impulse/group-delay/fidelity (`SFF`).
   - `fdtd_matching()` (`fdtd_matching.cpp`, item 544) computes first-order sensitivity (`dZ/dY`, `dS11/dY`) of already-placed ideal RLC parts plus a scalar parallel-RC Bode-Fano check — it performs **zero matching network synthesis**, **zero Touchstone `.s2p` component optimization**, **zero E-series quantization**, and **zero VNA de-embedding**.
4. **Items 558–562 (`include/kr/em3d_contract.hpp`, `src/em3d_contract.cpp`, `tools/em3d_openems.py`, `tools/em3d_palace.py`) — External 3D EM adapters:**
   - `kr.em3d.cutout` v1 supports planar copper, vias, scalar dielectric plies, and axis-aligned surface lumped ports without drills — no solder-mask plies, no finite copper conductivity/roughness, no lumped matching elements, no MSL/coax waveports, no 3D enclosure/radome/phantom volumes, and no radiation air-box specification.
   - `tools/em3d_openems.py` (`openEMS 0.37.0`, GPL-3.0 subprocess) hardcodes `PML_4`, PEC metal (`AddMetal`), DC-centered Gaussian pulse (`f0=0`), S-parameters/RL/TDR only — **zero `PML_8`, zero `AddConductingSheet`, zero `CreateNF2FFBox`/`CalcNF2FF` far-field/efficiency/gain extraction**.
   - `tools/em3d_palace.py` (`AWS Palace v0.20.0`, Apache-2.0 subprocess + `Gmsh`) hardcodes PEC cavity removal, 1st-order `Absorbing` outer box, uniform linear frequency sweep, and S-parameter/RLGC/E-slice extraction — **zero `Conductivity` surface loss, zero `WavePort`, zero `AdaptiveTol` PROM sweep, zero `FarField` extraction**.
   - No thin-wire Method-of-Moments (`NEC-2` / `nec2c` / `PyNEC`) adapter exists for discrete external wire/whip/dipole/helical/Yagi antennas.
5. **Items 406, 667 & 642–647 (`include/kr/emc_audit.hpp`, plus `merge-train-28` `tools/prompt_spec.py` / `prompt_schematic.py` / `prompt_board_build.py`):**
   - Item `406` screens *unintentional* radiator EMC (clock/switching harmonics, edge slots, I/O TVS distance); item `667` models unintentional LISN/cable receivers. Neither covers *intentional* radiator radio rules (`FCC §15.247`/`§15.249`/`§15.517`, `ETSI EN 300 328`/`EN 300 220-2`, `ISED RSS-247`), `KDB 996369` modular antenna grant boundaries, harmonic EIRP screening, or OTA `TRP`/`TIS` link closure.
   - Prompt-to-PCB (`642`–`647`) supports 14 non-RF circuit block kinds and flags RF keywords as `review_required`, with zero PCB or discrete antenna block synthesis.

---

## 2. Executive Architecture Blueprint: End-to-End PCB + Discrete Antenna Integration

HyperRoute can integrate full PCB and discrete antenna engineering cleanly without duplicating existing infrastructure or compromising its determinism, license hygiene, or physics honesty:

```
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ 1. SPECIFICATION & PROMPT-TO-PCB (Items 642–647 + New Item 13)                         │
│    BoardSpec wireless blocks (pcb_antenna, chip_antenna, rf_connector_launch, nfc_coil)│
│    -> Verified schematic symbols + Pi/T matching footprints + RF review_required gate  │
└──────────────────────────────────────────┬─────────────────────────────────────────────┘
                                           ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ 2. LIBRARY CONSTRAINTS, STACKUP & PLACEMENT (Items 42, 67, 103, 443, 602, 650 + Item 1)│
│    • Part/topology-specific antenna contract: all-layer vs single-layer vs patch-gnd   │
│      keepouts, corner/edge mounting, min counterpoise, spring travel, FPC/LDS 3D env   │
│    • Causal dispersive stackup + solder mask + copper roughness (Item 650)             │
│    • Enforced in automated placement (42/103), zone fill (65/68), and STEP 3D (443)    │
└──────────────────────────────────────────┬─────────────────────────────────────────────┘
                                           ▼
┌──────────────────────────────────────────┴─────────────────────────────────────────────┐
│ 3. GEOMETRY SYNTHESIS & RF FRONT-END AUDIT (Item 611 + New Items 2, 3, 4, 5, 6)        │
│   ┌─────────────────────────────────────┐  ┌─────────────────────────────────────────┐ │
│   │ PCB Antenna Synthesizers (Items 4–6)│  │ Discrete Launch & FE (Items 2, 3)       │ │
│   │ • 2.4 GHz IFA/MIFA/PIFA/dipole/slot │  │ • SMA/RP-SMA/SMP/U.FL/MHF4 launch pads, │ │
│   │ • Sub-GHz ISM, dual/tri-band WLAN   │  │   per-layer antipads, CPWG tapers,      │ │
│   │ • UWB monopole/Vivaldi/bowtie       │  │   via fences, wrench/bulkhead clearance │ │
│   │ • 13.56 MHz NFC spiral + PyPEEC(562)│  │ • RF front-end chain audit: Pi/T shunts,│ │
│   │ • GNSS RHCP patch & mmWave arrays   │  │   baluns, switches, diplexers, SAW/LNA  │ │
│   │   + etch-tolerance sensitivity      │  │   Friis NF, shield-can cavity/notches   │ │
│   └──────────────────┬──────────────────┘  └────────────────────┬────────────────────┘ │
└──────────────────────┴───────────────────┬──────────────────────┴──────────────────────┘
                                           ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ 4. MATCHING SYNTHESIS & VNA TUNING (Items 400, 404, 541, 544, 555, 664 + New Item 7)   │
│    • Automated L / Pi / T / multi-band synthesis from simulated or VNA .s1p/.s2p       │
│    • IEEE 370 / OSL / 2x-thru de-embedding (explicit port-extension error disclosure)  │
│    • Real vendor SMD .s2p models (finite Q, ESR, ESL, SRF) + pad parasitics            │
│    • Stocked E-series quantization, Monte Carlo tolerance yield, Smith Chart, BOM sync │
└──────────────────────────────────────────┬─────────────────────────────────────────────┘
                                           ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ 5. FULL-WAVE RADIATION, MIMO & ENV DETUNING (Items 538–546, 558–562, 694 + Items 8–11) │
│    • kr.em3d.cutout v2: mask, lossy copper, lumped parts, waveports, 3D bodies/phantoms│
│    • Solvers (strict subprocess/file license isolation):                               │
│      - openEMS v0.37+ (FDTD + PML_8 + AddConductingSheet + NF2FF)                      │
│      - AWS Palace v0.20+ (FEM + converged ABC + Conductivity + WavePort + PROM + FF)   │
│      - Native FdtdHuygens (upgraded to complex E_theta/E_phi phasors)                  │
│      - NEC-2 / nec2c / PyNEC (wire MoM for external whips/dipoles/helices/Yagis)       │
│    • Metrics: S11/VSWR/BW, eta_rad vs eta_tot, IEEE gain vs realized gain, 2D/3D cuts, │
│      Ludwig-3, RHCP/LHCP + AR, UWB GDV/SFF, far-field MIMO ECC/MEG/TARC, coexistence   │
│    • Assembly detuning: plastic/metal housing, battery, LCD, cables, head/hand phantom │
│      + strictly labeled unvalidated 1g/10g SAR pre-screen & KDB 447498 exclusion calc  │
└──────────────────────────────────────────┬─────────────────────────────────────────────┘
                                           ▼
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ 6. INTENTIONAL-RADIATOR REGULATORY & OTA CLOSURE (Items 406, 566, 667 + New Item 12)   │
│    • FCC §15.247/249/517/205/209, ETSI EN 300 328/220-2, ISED RSS-247 limit tables     │
│    • Modular grant & KDB 996369 boundary audit (Class II permissive change triggers)   │
│    • Conducted harmonic + out-of-band G_real EIRP risk + OTA TRP/TIS link closure      │
└────────────────────────────────────────────────────────────────────────────────────────┘
```

### Critical Physics, Solver & Honesty Boundaries (Non-Negotiable Engineering Guardrails)

Every proposed item enforces strict physical and version-pinned honesty rules documented across `REPORT-01.md`–`REPORT-03.md`:

1. **No gain, efficiency, axial ratio, or compliance verdict from geometry alone:** Analytical synthesis and geometric DRC produce a verifiable *starting layout*; they never certify installed radiation efficiency, gain, polarization, or regulatory compliance.
2. **Matching (`S11 <= -10 dB`) != radiation efficiency:** `-10 dB` return loss means 90% of incident power is *accepted*, not radiated (e.g., TI SWRA730's compact 433 MHz configuration achieves 22.8 MHz bandwidth at only 19.2% efficiency; resistive loss can improve `S11` while destroying gain). HyperRoute must always report `eta_rad`, `eta_tot`, IEEE gain (`G = eta_rad * D`), and realized gain (`G_real = eta_tot * D`) distinctly.
3. **Solver version caveats pinned from primary documentation:**
   - **AWS Palace `v0.20.0`** (qualified in item `560`): tagged `boundaries.md` states electromagnetic PML is **not implemented**; adapters must use and converge 1st/2nd-order `Absorbing` boundaries (monitoring 2nd-order ABC passivity for evanescent fields) and respect `v0.20.0`'s 1 W time-averaged incident-power normalization rather than assuming PML exists.
   - **openEMS `v0.37.0`** (qualified in item `561`): official SAR docs explicitly warn that **none** of its 1 g/10 g spatial averaging methods has been validated against `IEC/IEEE 62704-1`. Any HyperRoute SAR readout must be labeled `unvalidated_prescreen_only`, never compliance.
   - **NEC-2 / `nec2c` / `PyNEC`**: valid only for thin wires (`0.001*lambda < dl < 0.1*lambda`, `dl >= 4a`, `2*pi*a/lambda << 1`) over free space or infinite Sommerfeld-Norton earth (`z > 0`); must explicitly refuse finite multilayer dielectric PCBs. (`NEC-4.2` is proprietary LLNL-licensed and excluded.)
4. **No universal myth constants:**
   - Solder-mask frequency shift is NOT a hardcoded `2–6%` constant (measured 2.4 GHz MIFAs shifted ~0.8–0.9%); model actual LPI thickness, `Dk`, `Df`, and mask openings.
   - Chip-antenna clearance is NOT universally "all-layer void" (e.g., Taoglas `UWA.01` requires `7.5 x 6 mm` all-layer clearance, while Johanson `2450AT42E0100001E` is an above-metal design requiring ground beneath it). Encode part-specific drawings.
   - Lossless Blanch S-parameter `ECC` is NOT valid for lossy/low-efficiency antennas (absorption masks correlation); require embedded complex 3D far-field `ECC` whenever full-wave patterns exist, and refuse uncalibrated S-only `ECC` as a pass gate.
5. **License isolation:** `openEMS` (`GPL-3.0`), `Gmsh` (`GPL-2.0-or-later`), `nec2c`/`PyNEC` (`GPL`), and `AWS Palace` (`Apache-2.0`) remain strictly out-of-process file-based subprocess adapters (`tools/em3d_*.py`), never linked into `kr_core` (`AGPL-3.0-or-later`).

---

## 3. Frequency-Band & Antenna-Type Capability Matrix

### A. PCB-Integrated Antennas

| Band / Service | Typical PCB Topologies | Analytical / Parametric Scope & Error Bound | Mandatory Full-Wave / Measured Gate | Primary Solver Regime | Key Verification Benchmarks & Metrics |
|---|---|---|---|---|---|
| **NFC / HF RFID (`13.56 MHz`)** | Planar rectangular / circular spiral loops with underpass + differential/SE EMC filter & tank | Modified Wheeler / circular spiral / Greenhouse segment inductance (`~2–5%` isolated `L` error); tank `C_tot`, differential EMC pole `f_c = 1/(2*pi*sqrt(L0*C0))`, mode-specific loaded `Q` damping | Always verify with ferrite (`mu_r' = 40–150`, `mu_r'' < 3`), battery/metal backing, and enclosure; measure `L`, `R_s`, `SRF`, and ISO 14443/15693 pulse waveforms | **Quasistatic PEEC** (`PyPEEC`, item `562`) + SPICE (`404`); open-box FDTD impractical (`lambda_0/4 = 5.53 m`) | ST `AN2866` (`926 nH`, `6.96 pF`, `62.7 MHz` SRF), NXP `AN11276`/`AN13219`, TI `SLOA241C` |
| **Sub-GHz ISM (`433 / 868 / 915 MHz`)** | Meandered monopole, IFA/MIFA, helical PCB trace, differential printed loop | Chu bound `Q_rad >= (ka)^-3 + (ka)^-1` feasibility screen; `lambda_0/4` (`173 / 86 / 82 mm`) counterpoise scale; verified reference geometry + Pi match | Mandatory full-wave whenever ground plane, thickness, or enclosure differs from reference (`5–10%` initial prototype frequency drift common) | **openEMS FDTD** (`PML_8` + `lambda_0/4` air) or **Palace FEM** (narrowband/high-Q) | TI `DN024` (`38 x 25 mm` monopole), `DN023` (`43 x 20 mm` IFA), `SWRA730` (`433 MHz`, `19.2%` efficiency baseline) |
| **GNSS (`L1 1575.42`, `L2 1227.60`, `L5 1176.45 MHz`)** | Truncated-corner / notched single-feed RHCP patch, dual-feed 90° hybrid patch, stacked FR-4 patch (vs ceramic patch) | Hammerstad/Balanis cavity/TL starting `W`, `L`, `eps_eff`, `Delta L`, inset `R_in(y)`, Friis noise cascade (`F_tot`) for SAW/LNA ordering | **Strictly mandatory** for RHCP handedness, zenith/low-elevation Axial Ratio (`AR <= 3 dB` requires `< 1.41:1` amp / `< 19.5°` phase balance), and finite ground diffraction | **Palace FEM** (conformal corner/notch + narrowband) or **openEMS FDTD** (long ring-down) | Canonical patch `S11`, RHCP vs LHCP partial gain, `AR(theta, phi)`, active LNA/SAW blocker & NF check |
| **`2.4 GHz` ISM (`2400–2483.5 MHz` BLE/WLAN/Thread)** | Printed IFA, MIFA, PIFA, folded monopole, planar dipole, ground slot | Reference-exact template synthesis (`TI AN043/SWRA117D`, `SWRU120D`, `Infineon AN91445`, `SiLabs AN1088`), stackup-aware feed width, topology-specific keepout | Prototypeable from exact reference + Pi match if stackup/ground preserved; **mandatory full-wave** on modified ground, different dielectric height, or enclosure | **openEMS FDTD** (broadband, fast) cross-checked with **Palace FEM** | `TI AN043` (`15.2 x 5.7 mm` MIFA), `openEMS` `32 x 40 mm` probe-fed patch (`eps_r = 3.38`), `S11 <= -10 dB`, `eta_tot`, pattern |
| **Dual / Tri-Band WLAN (`2.4 / 5.15–5.85 / 5.925–7.125 GHz`)** | Branched IFA, coupled parasitic monopole, quasi-Yagi, slot, bow-tie | Initial branch-length mode heuristics (`lambda_g/4` / `lambda_g/2`), feed impedance, multi-band matching synthesis | **Strictly mandatory** — coupled branches & higher-order modes shift jointly and change polarization/patterns across 5–7.125 GHz | **openEMS FDTD** (single wideband transient covers `2–8 GHz`) | Multi-band `S11`, per-band `eta_tot`, MIMO `|S21|`, far-field `ECC`, `TARC`, `MEG` |
| **UWB (`3.1–10.6 GHz`, IEEE 802.15.4z Ch 5 `6.49` / Ch 9 `7.99 GHz`)** | Elliptical/circular disc monopole w/ partial ground, Vivaldi tapered slot, bow-tie dipole | Disc/slot scaling & partial-ground feed gap synthesis; AoA baseline `2*pi*d*sin(theta)/lambda_0` check | **Strictly mandatory** — impedance match alone does not prove pulse fidelity, phase-center stability, or `< 100 ps` (`~30 mm` 1-way) group-delay variation | **openEMS FDTD** (native time-domain impulse response + wideband `H(f, theta, phi)`) | `S11 <= -10 dB` over Ch 5/9 (`499.2 MHz` BW), `Delta tau_g`, `SFF`, angular phase-center stability |
| **Cellular / LPWAN / 5G FR1 (`698–960`, `1710–2690`, `3300–3800 MHz`)** | Loaded PIFA/loop/slot with RF-switch / DTC **aperture tuning** (pure passive PCB trace rarely viable at `< 1 GHz` in small volume) | Chu-Harrington volume screen; per-state aperture-switch / matching-network co-simulation; switch frequency/linearity/power rating check | **Strictly mandatory** across every switch state, housing, battery, and head/hand phantom (low-band efficiency often `15–25%`) | **Palace FEM** (complex 3D chassis/enclosure) + **openEMS FDTD** + SPICE switch state sweep | Per-state `S11`, `eta_tot`, TRP/TIS impact, switch harmonic & off-capacitance budget |
| **mmWave (`24 / 60 / 77–81 GHz`)** | Inset-fed & aperture-coupled microstrip patches, series-fed columns, corporate arrays (Wilkinson, `lambda/4` transformers) | Patch starting `W`/`L`, grating-lobe bound `d < lambda_0/(1+sin(theta_max))`, Wilkinson `70.7 Ω`/`100 Ω`, stackup dispersion & Huray/Hammerstad roughness (`650`) | **Strictly mandatory** including fabrication etch-bias sweep (`±15–25 µm` shifts 77 GHz `L ≈ 1.064 mm` patch by `∓1.0–1.6 GHz`), surface waves, and roughness loss | **Palace FEM** (conformal fine features, thin `0.127 mm` RO3003/LCP) + **openEMS FDTD** | Realized gain, sidelobe level, beam squint, etch-corner `f_res` spread, feed-network insertion loss |

### B. Discrete (Non-PCB) Antennas

| Discrete Antenna Family | Mechanical & PCB Integration Contract | Analytical / CAD Scope | Mandatory Full-Wave / Measured Gate | Primary Solver Regime | Key Verification Metrics |
|---|---|---|---|---|---|
| **Ceramic / LTCC / Dielectric Chip SMT** | Part-specific keepout (all-layer void vs single-layer vs above-metal ground), corner vs center-edge placement, min reference ground counterpoise, feed orientation, inline Pi matching pads | Deterministic rule-area generation, orientation/mirror guards, counterpoise length warning (`lambda_0/4` heuristic), real-part matching optimization from vendor/VNA `.s1p` | VNA measurement on actual host board + enclosure; full-wave when board size/shape deviates from reference EVB or enclosure sits `< 5 mm` away | **VNA `.s1p` + Lumped Match Optimizer** (primary); **openEMS / Palace** (with vendor/dielectric body model) | Installed `S11`, matching insertion loss (transducer gain), OTA efficiency vs reference EVB |
| **External Coaxial Connectorized (`SMA`, `RP-SMA`, `SMP`, `U.FL`/`MHF4`, `MMCX`, `TNC`) + Whip / Dipole / Helix** | Launch footprint, per-layer reference antipads, CPWG width/gap taper, via-fence pitch (`<= lambda_g/10..lambda_g/20`), through-hole stub/backdrill, wrench/bulkhead/cable-bend clearance, balun/choke for balanced dipoles | CPWG impedance & taper geometry, via-fence synthesis (`611`), mechanical clearance (`443`), thin-wire external radiator synthesis | **Mandatory 3D EM launch check** for `> 3–6 GHz` (and always at `18/40 GHz`); counterpoise & coax common-mode verification for whips/dipoles | **Palace FEM** (curved 3D connector + antipads + waveport) + **NEC-2 MoM** (wire/whip/dipole/helix) | Launch `S11 <= -15..-20 dB`, `S21`, TDR step, external wire gain/pattern & earth/chassis counterpoise |
| **Stamped-Metal / Sheet-Metal PIFA / Spring-Contact (Pogo / C-Clip)** | Dual-contact feed + ground-short spacing, working compression (`20–30%` free height) & travel stackup tolerance, qualified contact plating (Ni-barrier Au, not generic ENIG), under-antenna component height cap | Mechanical tolerance stackup check, contact-pad/keepout DRC, feed-to-short loop audit, Pi matching synthesis | Full-wave with stamped 3D metal STEP geometry + housing + battery; mechanical compression/contact-resistance verification | **Palace FEM** (3D stamped metal + housing) or **openEMS FDTD** | Contact travel margin, installed `S11`, `eta_rad`, multi-band efficiency |
| **FPC Peel-and-Stick & Cable-Fed Internal** | Enclosure wall recess/curvature, adhesive dielectric loading, `>= 0.5 mm` spacer/clearance, coax routing away from DC-DC/clocks, cable bend radius (`<= 30°` exit), shield grounding | 3D STEP wall clearance & cable-transit audit (`443`/`456`), coax shield ground continuity, matching network provisioning | Always verify installed with actual plastic housing, adhesive, battery, and fixed coax dress (cable movement alters match) | **Palace FEM** (curved enclosure + FPC) / **openEMS** + **VNA + OTA** | Wall-loaded `Delta f_res`, cable-position repeatability, installed `eta_tot` |
| **3D LDS / MID (Laser Direct Structuring)** | PCB spring-clip land datum locked to enclosure STEP, 3D metallization clearance (`>= 0.2–0.3 mm`), draft angle (`>= 3°`), imported 3D RF exclusion envelope | STEP/MCAD datum sync (`443`/`613`), 3D physical + RF exclusion envelope DRC, spring-clip contact audit | **Strictly mandatory** 3D conformal FEM with actual molded resin `Dk`/`Df` + plated trace geometry + assembled PCB/battery | **Palace FEM** (conformal tetrahedral mesh of 3D molded surface) | 3D contact alignment, installed `S11`, efficiency, pattern, body/hand detuning |

---

## 4. Deduplication Audit Against Existing HyperRoute Plan Items (`1`–`700`)

Every relevant item in `1`–`700` was inspected to guarantee **zero overlap** in `proposed_plan_items.json`:

| Existing Item(s) | Status (2026-12-29) | What HyperRoute Already Has / Plans | What Is Genuinely Missing for End-to-End Antenna Design | Owned by New Proposed Item |
|---|---|---|---|---|
| `42`, `65`, `67`, `68`, `103` | Done | Placement I/O, KiCad rules/keepouts, copper pours, generic edge-connector placement | Part-specific antenna keepout contracts (all-layer vs single-layer vs patch-ground), corner/center-edge & counterpoise placement constraints, spring-contact/FPC/LDS 3D RF envelopes | **`#1` (`antenna-part-constraints-and-placement`)** |
| `537` | Done | Read-only bare outer microstrip + single manual rectangular rule audit (`antenna_feed_audit.cpp`); refuses CPWG, shunt parts, multi-pin RFICs | Multi-branch RF front-end chain audit (Pi/T shunt pads, baluns, switches, diplexers, SAW/BAW, harmonic filters, FEMs, Friis NF cascade, shield-can cavity resonance & feed-through notches) | **`#1`**, **`#3` (`rf-frontend-chain-and-shield-can-layout-audit`)** |
| `567`, `611`, `661` | `567`/`611` Done; `661` Open | Differential pad cutouts (`567`), via grids/fences + 8 planar transmission-line passives (`611`), high-speed *differential* via-transition optimization (`661`) | Single-ended coaxial RF connector launches (`SMA`/`RP-SMA`/`SMP`/`U.FL`/`MHF4`/`MMCX` antipads, CPWG tapers, via rings, mechanical wrench/bulkhead clearance) AND all PCB antenna synthesizers (`IFA`/`MIFA`/`PIFA`/monopole/dipole/slot/UWB, `13.56 MHz` NFC coils, GNSS RHCP patches, mmWave patch arrays) | **`#2` (`rf-connector-launch-and-cpwg-transition-synthesis`)**, **`#4`**, **`#5`**, **`#6`** |
| `541`, `544`, `555`, `400`, `404`, `664` | `541`/`544`/`555`/`400`/`404` Done; `664` Open | FDTD coupon VNA diff (`541`), ideal RLC first-order sensitivity & scalar Bode-Fano (`544`), MLCC rail sweep (`555`), SPICE & general Monte Carlo (`404`/`664`) | Automated `L`/`Pi`/`T`/multi-band matching topology synthesis from simulated or VNA `.s1p`/`.s2p`, IEEE 370 / OSL / 2x-thru de-embedding, real vendor SMD `.s2p` (`Q`/ESR/ESL/SRF) + pad parasitics, stocked E-series quantization, transducer-gain optimization, interactive Smith Chart, schematic/PCB/BOM writeback | **`#7` (`lumped-matching-synthesis-and-vna-tuning`)** |
| `515`, `538`–`546`, `558`–`562`, `568` | `515`/`538`–`545`/`558`–`562`/`568` Done; `546` In Progress | `kr.em3d.cutout` v1, native FDTD scalar `FdtdHuygens` (`543`), `openEMS` (`561`, `PML_4`/PEC/S-params only), `Palace` (`560`, `Order 1` ABC/PEC/S-params only), `PyPEEC` (`562`), SI validation fixtures (`568`) | `kr.em3d.cutout` v2 (mask, finite copper conductivity, lumped elements, MSL/coax waveports), `openEMS` `PML_8` + `AddConductingSheet` + `NF2FF`, `Palace` `Conductivity` + converged `Absorbing` + `WavePort` + `AdaptiveTol` + `FarField`, complex `(E_theta, E_phi)` in native `FdtdHuygens`, Ludwig-3/RHCP/LHCP/`AR`/UWB `GDV`/`SFF`, canonical radiating antenna benchmarks, and isolated `NEC-2` wire MoM adapter | **`#8` (`em3d-radiation-farfield-extraction`)**, **`#9` (`wire-antenna-mom-solver-adapter`)** |
| `542`, `558` | Done | Multiport SI discontinuity S-parameters & TDR (`542`) | Multi-antenna MIMO embedded complex far-field `ECC` (rejecting lossy S-only `ECC`), environment-weighted `MEG`, phase-swept `TARC`, decoupling layout checks (neutralization line/DGS/parasitic), and multi-radio coexistence blocker/noise/IM budgets | **`#10` (`mimo-diversity-isolation-and-coexistence-analysis`)** |
| `443`, `538`, `670`, `694` | `443`/`538` Done; `670`/`694` Open | Mechanical STEP collision (`443`), lossless box `FieldBody` (`538`), thermal CFD (`670`), parametric enclosure shell (`694`) | 3D RF environmental detuning (plastic/metal housing, battery, LCD, attached cables, standardized `IEC/IEEE 62209-1528` / `KDB 865664` tissue phantoms) coupled into `openEMS`/`Palace` + strictly labeled unvalidated `1 g`/`10 g` SAR pre-screening & `FCC KDB 447498` exclusion checks | **`#11` (`enclosure-body-phantom-detuning-and-sar-prescreen`)** |
| `406`, `566`, `667` | `406`/`566` Done; `667` Open | Unintentional EMC geometry audit (`406`), part-by-physics bench ledger (`566`), unintentional LISN/cable fixture model (`667`) | Intentional-radiator regulatory profiles (`FCC §15.247`/`249`/`517`/`205`/`209`, `ETSI EN 300 328`/`220-2`, `ISED RSS-247`), `KDB 996369` modular antenna grant boundary checks, conducted-harmonic + antenna `G_real` EIRP screening, OTA `TRP`/`TIS` link closure | **`#12` (`intentional-radiator-regulatory-ota-link-prescreen`)** |
| `642`–`647` | Done (`merge-train-28`) | Prompt-to-PCB `kr_board_spec_v1` (14 non-RF blocks), 74-part catalog, KiCad 10 layout builder, Browser Studio | Typed wireless antenna blocks (`pcb_antenna`, `chip_antenna`, `rf_connector_launch`, `nfc_coil_antenna`), verified RF/antenna catalog parts, automatic edge/corner keepout layout, `537`/`558` handoff, and mandatory RF unverified-radiation disclosures | **`#13` (`prompt-to-pcb-wireless-antenna-blocks`)** |
| `650`, `668` | Open | Dispersive stackup & Huray roughness (`650`); cavities, embedded passives, hatched flex & copper coins (`668`) | Consumed directly as upstream inputs by new items `#2`, `#3`, `#4`, `#6`, and `#8` (no duplication) | Upstream dependencies |

---

## 5. Ranked Candidate Plan Items (13 Genuinely New Items)

Full machine-readable specifications (including `scope`, `tests`, `done_when`, `kill_criterion`, and `depends_on` in `1`–`700`) are stored in [proposed_plan_items.json](proposed_plan_items.json). All slugs, titles, and proposed HyperRoute APIs are strictly brand-free.

### Priority `P0` — Core End-to-End Antenna Foundation (5 Items)

1. **`antenna-part-constraints-and-placement` (`both`, `P0`)** — Part-specific antenna keepouts (all-layer void, single-layer, patch-ground, ground-slot), counterpoise rules, corner/center-edge placement, spring-contact travel/plating, FPC/LDS 3D exclusion envelopes, enforced in placement (`42`/`103`), pours (`65`/`68`), and STEP checks (`443`).
2. **`pcb-antenna-parametric-synthesizer-ism-uwb` (`pcb`, `P0`)** — Stackup- and solder-mask-aware parametric KiCad 10 PCB antenna generator (`2.4 GHz` IFA/MIFA/PIFA/monopole/dipole/slot, sub-GHz ISM, dual/tri-band `2.4/5/6 GHz`, UWB monopole/Vivaldi/bowtie) with Chu-Harrington screening, auto-generated keepouts/shorting vias/Pi-match pads, and direct `Em3dPort` export (`558`).
3. **`rf-connector-launch-and-cpwg-transition-synthesis` (`discrete`, `P0`)** — Parameterized coaxial connector launch generator (edge-launch & through-hole SMA/RP-SMA, SMP, MMCX, micro-coax snap) synthesizing center-pad tapers, per-layer reference antipads, CPWG tapers, via-fence rings, mechanical wrench/bulkhead clearance, and automated 3D EM launch sweeps (`558`/`560`/`561`).
4. **`lumped-matching-synthesis-and-vna-tuning` (`both`, `P0`)** — Automated `L`/`Pi`/`T`/multi-band matching synthesizer from simulated or VNA `.s1p`/`.s2p` with IEEE 370 / OSL / 2x-thru de-embedding, real discrete SMD `.s2p` models (finite `Q`/ESR/ESL/SRF) + pad parasitics, stocked E-series quantization, tolerance Monte Carlo yield, transducer-gain optimization, interactive Smith Chart, and atomic schematic/PCB/BOM writeback.
5. **`em3d-radiation-farfield-extraction` (`both`, `P0`)** — `kr.em3d.cutout` v2 (solder mask, finite copper conductivity, lumped elements, MSL/coax waveports, radiation air box) + `openEMS` (`PML_8`/`AddConductingSheet`/`NF2FF`) + `Palace` (`Conductivity`/converged `Absorbing`/`WavePort`/`AdaptiveTol`/`FarField`, respecting `v0.20.0` no-PML & 1 W norm) + native `FdtdHuygens` complex `(E_theta, E_phi)` phasors yielding `S11`/VSWR/BW, `eta_rad`, `eta_tot`, IEEE vs realized gain, 2D/3D patterns, Ludwig-3, RHCP/LHCP + Axial Ratio, UWB `GDV`/`SFF`, and canonical radiation benchmark regression.

### Priority `P1` — Specialized Bands, Wire MoM, RF Front-End, MIMO & Real-World Detuning (6 Items)

6. **`rf-frontend-chain-and-shield-can-layout-audit` (`both`, `P1`)** — Generalized RF signal-chain audit extending `537` to shunt Pi/T pads, CPWG, differential baluns, switches, diplexers, SAW/BAW filters, harmonic low-pass filters, PA/LNA FEMs (Friis NF cascade & SAW placement), and shield-can perimeter via-fence, notch feed-through, and rectangular `TE/TM` cavity resonance checks.
7. **`nfc-hf-loop-coil-synthesizer-and-tank-tuning` (`pcb`, `P1`)** — `13.56 MHz` planar rectangular/circular multi-turn NFC/RFID coil generator with modified Wheeler + Greenhouse inductance (cross-checked via `PyPEEC` `562`), parasitic `C_p`/SRF, differential/single-ended EMC filter (`L0`/`C0`), mode-specific loaded `Q` damping, receiver divider, and ferrite-backing (`mu_r'`, `mu_r''`) detuning gates.
8. **`gnss-cp-patch-and-mmwave-array-synthesizer` (`pcb`, `P1`)** — Single-feed truncated-corner/notched and dual-feed 90°-hybrid GNSS (`L1`/`L2`/`L5`) RHCP patch synthesizer plus `24`/`60`/`77–81 GHz` inset/series/corporate patch array synthesizer with grating-lobe bounds, dispersive laminate/roughness coupling (`650`), and mandatory fabrication etch-bias (`±10–25 µm`) resonance sensitivity & full-wave EM gates.
9. **`wire-antenna-mom-solver-adapter` (`discrete`, `P1`)** — Process-isolated offline thin-wire Method-of-Moments adapter (`nec2c` / `nec2++` / `PyNEC`, `GPL` isolated via files) for discrete external wire, whip, monopole, dipole, helical, and Yagi antennas with strict NEC-2 segmentation/radius/Sommerfeld-Norton validity gates and explicit refusal of multilayer dielectric PCBs.
10. **`mimo-diversity-isolation-and-coexistence-analysis` (`both`, `P1`)** — Multi-antenna embedded complex 3D far-field `ECC` (refusing uncalibrated lossy S-only `ECC`), environment-weighted `MEG`, phase-swept `TARC`, port isolation `|S21|`, decoupling layout audits (neutralization lines, ground slots/DGS, parasitic scatterers), and simultaneous-radio blocker/TX-noise/harmonic coexistence budgets.
11. **`enclosure-body-phantom-detuning-and-sar-prescreen` (`both`, `P1`)** — 3D environmental detuning pipeline importing plastic/metal enclosures, batteries, LCDs, attached cables, and standardized homogeneous head/body/hand tissue phantoms (`IEC/IEEE 62209-1528` / `FCC KDB 865664`) into full-wave EM to quantify bare-vs-installed detuning/efficiency loss, plus strictly labeled unvalidated `1 g`/`10 g` SAR pre-screening and `FCC KDB 447498` / `§1.1310` exclusion checks.

### Priority `P2` — Regulatory Pre-Checks & Prompt-to-PCB Wireless Workflows (2 Items)

12. **`intentional-radiator-regulatory-ota-link-prescreen` (`both`, `P2`)** — Jurisdiction/band intentional-radiator pre-check tables (`FCC §15.247`/`249`/`517`/`205`/`209`, `ETSI EN 300 328`/`220-2`, `ISED RSS-247`), `KDB 996369` modular grant boundary audit, conducted-harmonic + antenna `G_real` EIRP risk screening, and OTA `TRP`/`TIS` + directional link-budget closure (explicitly non-certification).
13. **`prompt-to-pcb-wireless-antenna-blocks` (`both`, `P2`)** — Typed wireless antenna blocks (`pcb_antenna`, `chip_antenna`, `rf_connector_launch`, `nfc_coil_antenna`) in Prompt-to-PCB (`642`–`647`) with verified RF catalog footprints/matching networks, automatic edge/corner keepout floorplanning, `537`/`558` audit/cutout handoff, and mandatory RF unverified-radiation disclosures.
