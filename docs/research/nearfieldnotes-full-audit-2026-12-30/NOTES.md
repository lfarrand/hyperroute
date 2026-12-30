# Near Field Notes Full-Site Technical Audit (`https://nearfieldnotes.com`, 2026-12-30)

Two independent deep-research sessions using Parallel CLI (`parallel-cli`) — one on Codex (Faradyne) ChatGPT Astra 6.3 High and one on Antigravity Neon 4 High — crawled and extracted **100% of `https://nearfieldnotes.com`** (**281** canonical HTML pages, all **90** published technical notes `Note 1`–`Note 94`, and all **79** glossary entries) and cross-referenced every technique, equation, simulation fixture, failure mode, and measurement-to-simulation workflow against HyperRoute `merge-train-29` (`a24c8cc8f`, plan items `1`–`791`, `970` C++ source/header files).

Nothing in this archive is built or shipped. All quantitative examples from `nearfieldnotes.com` remain conditional on their stated fixtures and are cited only as bounded verification references, never as universal design rules or substitute safety certifications.

## Coverage Against HyperRoute Items `1`–`791`

- **Already implemented (`20` notes directly covered, plus open Phase CF extensions `739`–`747`):** Antenna counterpoise & far-field (`707`, `709`, `711`, `712`), coupled switching stress & circuit-vs-field triage (`558`–`568` from Note 91), eye diagrams & BER/COM (`651`), via stubs & backdrill (`340`, `609`, `661`; open `742`), laminate dispersion (`650`, `716`; open `741`/`744`), setup/hold (`652`, `665`), crystal gain margin (`730`), LNA/SAW/BAW (`713`), ISO 26262 ASIL/FMEDA (`672`), cable shields (`692`), and AI spatial/VLM/MCP workflows (`71`, `267`, `752`, `757`, `785`).
- **Deduplicated net-new & concrete-gap additions (`Phase CN`, Wave 36, items `792`–`809`):** Both independent audits converged on the exact same top P0 priorities (cross-domain back-powering, 2D/3D shunt spreading & sense-chain budgets, MOV broken-neutral runaway & fuse/PPTC/eFuse dynamics, connector shell ESD cap overvoltage & return corridors, and 2D surface flux/humidity leakage), complemented by magnetics stray-field & near-field scan correlation, dual-mechanism capacitor aging, 3-terminal feedthrough capacitors, high-speed reach/redriver/retimer & diode `C_j(V)`/CMC audits, whole-route cascaded TDR with measured capture correlation, RF feed tees & trace-vs-U.FL crossover, broadband PoC choke ladders, transient soldering & AlN thermal jumpers, MIPI C-PHY 3-wire trios, spread-spectrum & CDR replay, support-circuit/capture-integrity checks, and specialty power/thermoelectric/UHF-RFID models.

## Synthesis Map into Phase CN (Items `792` to `809`)

| Plan Item | Priority | Near Field Notes Sources | Core Capability Added |
|---:|:---:|---|---|
| **792** | `P0` | Note 33 (`back-powering`) | Cross-power-domain parasitic ESD-diode back-powering, discharge leak, I2C lock & POR reset-hold audit |
| **793** | `P0` | Notes 5, 19, 45 | 2D/3D intra-pad shunt copper spreading resistance, low-side PWM sample window & sense-chain accuracy budget |
| **794** | `P0` | Notes 35, 37 | Mains MOV broken-neutral TOV thermal runaway & fuse/PPTC/eFuse fault clearing and residual heat audit |
| **795** | `P0` | Note 2 (`usb-c-shell`) | Connector shell ESD bonding (`Direct` vs `HybridRC` `Q_esd/C` stress), tab `L dI/dt` & board return-corridor partition |
| **796** | `P0` | Notes 34, 53, 65 | High-impedance surface flux-residue & humidity leakage 2D sheet-conductance solver |
| **797** | `P1` | Notes 10, 64 | Floating bootstrap gate-drive cyclic charge balance, UVLO droop & nonlinear `Q_oss`/`E_oss` ZVS commutation boundary |
| **798** | `P1` | Notes 12, 36, 89 | Power inductor construction stray-field `V = M dI/dt`, ferrite-bead DC-bias collapse, spiral plane cutouts & registered near-field scan comparison |
| **799** | `P1` | Notes 13, 68 | Dual-mechanism electrolytic (seal cap + self-heating) & Class 2 MLCC decade aging with Day-1/Year-N rail ripple & droop corners |
| **800** | `P1` | Note 80 | Three-terminal feedthrough capacitor (`NFM`/`X2Y`) 2-port ESL model, ground-via placement & shared-return insertion loss |
| **801** | `P1` | Notes 42, 50, 88 | High-speed channel reach & redriver/retimer protocol topology, differential CMC 3rd-harmonic loss & ESD/TVS `C_j(V)` + snapback audit |
| **802** | `P1` | Note 16 (`tdr`) | Whole-route cascaded synthetic TDR with spec-exact edge filtering & measured TDR capture correlation back to PCB features |
| **803** | `P1` | Notes 25, 32 | Dual-antenna RF feed tee / open-stub quarter-wave notch, coaxial switch orientation & trace-vs-U.FL coax crossover |
| **804** | `P1` | Note 27 (`car-camera-coax`) | Broadband Power-over-Coax (PoC) multi-stage choke-ladder isolation, anti-resonance & DC bias saturation audit |
| **805** | `P1` | Notes 7, 79 | Transient plated-joint soldering time-to-liquidus thermal-relief audit & electrically isolated AlN thermal-jumper optimization |
| **806** | `P2` | Note 29 (`csi-trios`) | Coupled MIPI C-PHY 3-wire trio extraction (`Z_AB`, `Z_BC`, `Z_CA`), intra-trio skew & combo-PHY validator |
| **807** | `P2` | Notes 6, 58, 60 | Nonuniform spread-spectrum receiver replay (triangle+PRBS, PFM) & CDR clock-recovery eye replay under SSC/drift |
| **808** | `P2` | Notes 24, 77, 81–83, 86 | I2C/I3C mixed-drive pull-ups, optocoupler min-CTR/aging, real 0-ohm jumper ratings & logic-capture integrity before mixed-signal comparison |
| **809** | `P2` | Notes 15, 18, 22, 39–41, 62, 92, 94 | Series-cell mission energy/balancing cutoff, SIMO shared-inductor rail scheduling, two-port thermoelectric (TEC/TEG/stack) element & UHF RFID forward/backscatter link budget |

## Out-of-Scope Material Left Excluded on Purpose

Historical essays (FireWire vs USB, USB-C authorship, Superfund sites, HERT telemetry, chip supply-chain journeys), consumer explainers without board-layout verification contracts (Christmas lights, e-ink tags, meat thermometer, BLE RPA privacy), and pure IC-internal gateware/FEC/ADC-architecture tutorials remain outside HyperRoute's PCB/package EDA scope.
