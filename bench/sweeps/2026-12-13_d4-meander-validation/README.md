# Step D4 / Plan item 59: Offline differential-pair meander validation

> **Scope & claim boundary.** All S-parameters, skews, mode-conversion levels, impedances, and rankings in this report are simulated or analytical. No test coupon has been fabricated or measured on a calibrated VNA with IEEE Std 370 fixture de-embedding; hardware accuracy claims are explicitly withheld.
> All analysis and field-solver specification work is strictly offline (outside A* search).

## Provenance

The placeholder `<S4P_DIR>` replaces the common input folder in the saved report. The file names and SHA-256 values are unchanged.

- Published study: `https://github.com/copperheadhq/copperhead-research` (`diffpair-meanders`), commit `956fb2cbc589290783b6477a0fe05e879a86cc61`.
- Licence hygiene: upstream repository has no stated licence (`none_stated_not_vendored`). Raw `.s4p` files (30 files) were validated out-of-tree by `tools/meander_validation.py` with SHA-256 hashes recorded in `validation.json`; no third-party `.s4p` files or upstream scripts are vendored into HyperRoute.
- Port convention verified against Touchstone metadata and low-frequency thru paths: `1-2/3-4` (`1=P_near, 2=N_near, 3=P_far, 4=N_far`, 50 Ω single-ended, 100 Ω differential, 25 Ω common).

## Core geometry ranking and metrics (medium 40 µm mesh, 50 ps Gaussian edge, 0.1–20 GHz)

| Variant | Role | Skew (ps) | ± Bound (ps) | Bound source | η | |S_cd21| RMS (dB) | |S_dd11| max (dB) | Z_diff max (Ω) | Reciprocity | Passivity σ_max |
|---|---|---:|---:|---|---:|---:|---:|---:|---:|---:|
| `A` | straight | 0.00 | ±0.05 | borrowed (B) | — | -149.0 | -23.4 | 106.0 | 3.29e-07 | 0.9886 |
| `F` | broad | 2.29 | ±0.31 | borrowed (C) | 0.74 | -22.0 | -16.8 | 114.4 | 2.80e-03 | 0.9882 |
| `C` | sparse | 3.59 | ±0.31 | direct | 0.60 | -18.0 | -21.6 | 106.9 | 4.49e-03 | 0.9882 |
| `C_far` | remote | 4.36 | ±0.31 | borrowed (C) | 0.52 | -15.4 | -19.6 | 106.9 | 2.77e-03 | 0.9883 |
| `D` | dense | 5.16 | ±0.43 | direct | 0.44 | -14.9 | -19.8 | 106.9 | 3.35e-03 | 0.9884 |
| `B` | untuned | 9.28 | ±0.05 | direct | — | -10.2 | -20.7 | 107.1 | 2.38e-03 | 0.9887 |
| `E` | pair_excursion | 9.39 | ±0.05 | borrowed (B) | — | -10.1 | -21.4 | 108.1 | 2.93e-03 | 0.9884 |
| `F_cal` | broad_em_sized | 0.15 | ±0.31 | borrowed (C) | 0.77 | -27.8 | -16.7 | 115.0 | 2.01e-03 | 0.9881 |
| `C_cal` | sparse_em_sized | 0.56 | ±0.31 | borrowed (C) | 0.66 | -25.2 | -21.7 | 106.7 | 3.70e-03 | 0.9881 |
| `D_cal` | dense_em_sized | 1.90 | ±0.43 | borrowed (D) | 0.50 | -22.6 | -19.9 | 106.7 | 2.97e-03 | 0.9882 |

- **Published skew ranking reproduced:** `A < F < C < C_far < D < B` (matches `A < F < C < C_far < D < B`: **True**).
- **Mode-conversion (`|S_cd21|` RMS) ranking reproduced:** `A < F < C < C_far < D < B` (**True**).
- **All adjacent core variants separated beyond mesh uncertainty:** **True**.
- **Broad trombone impedance/return-loss trade-off confirmed:** **True** (F achieves lowest residual skew among equal-length bends at the cost of Z_diff peak 114.4 Ω and |S_dd11| -16.8 dB, while sparse C keeps |S_dd11| at -21.6 dB and Z_diff at 106.9 Ω).
- **Stripline ranking reproduced:** `F_sl < C_sl < D_sl < B_sl` (**True**).

## Edge-rate-dependent skew (Gaussian step, medium mesh)

| Variant | 20 ps* (out of 30 GHz band) | 35 ps | 50 ps | 100 ps | 200 ps | 300 ps | 50 ps raised-cosine |
|---|---:|---:|---:|---:|---:|---:|---:|
| `A` | 0.00 | 0.00 | 0.00 | 0.00 | 0.00 | 0.00 | 0.00 |
| `F` | 2.29 | 2.29 | 2.29 | 2.37 | 2.53 | 2.66 | 2.29 |
| `C` | 3.47 | 3.54 | 3.59 | 3.66 | 3.84 | 4.01 | 3.62 |
| `C_far` | 4.81 | 4.54 | 4.36 | 4.24 | 4.36 | 4.48 | 4.22 |
| `D` | 4.76 | 5.01 | 5.16 | 5.31 | 5.54 | 5.78 | 5.28 |
| `B` | 8.49 | 8.93 | 9.28 | 9.69 | 9.91 | 10.03 | 9.54 |

*The 20 ps Gaussian edge has a -20 dB bandwidth of 43.8 GHz, exceeding the 30 GHz simulation band (`in_band = false`); 35 ps (25.0 GHz) through 300 ps lie within the 30 GHz band. Following the published study, primary ranking is evaluated at 50 ps with 35–300 ps in-band sweeps.

## Mesh convergence (Roache GCI, 50 ps edge)

| Variant | 60 µm (ps) | 40 µm (ps) | 27 µm (ps) | 18 µm (ps) | Behaviour | Finest GCI (ps) | 40 µm bound (ps) |
|---|---:|---:|---:|---:|---|---:|---:|
| `B` | 9.54 | 9.28 | 9.25 | — | monotonic | ±0.02 | ±0.05 |
| `C` | 3.69 | 3.59 | 3.61 | — | oscillatory | ±0.31 | ±0.31 |
| `D` | 4.45 | 5.16 | 4.88 | 4.84 | monotonic | ±0.04 | ±0.43 |
| `S_loose` | -32.41 | -29.99 | -29.68 | — | monotonic | ±0.32 | ±0.70 |
| `S_ref` | 0.03 | 0.03 | 0.03 | — | monotonic | ±0.00 | ±0.00 |
| `S_tight` | -23.63 | -24.11 | -22.98 | — | oscillatory | ±3.39 | ±3.39 |

Mesh-by-mesh ranking invariance (`C < D < B` at 50 ps):
- `coarse` (60 µm): `C < D < B` (matches: **True**)
- `medium` (40 µm): `C < D < B` (matches: **True**)
- `fine` (27 µm): `C < D < B` (matches: **True**)

## Independent clean-room cross-check against published results.json

| Variant | ΔSkew 50 ps (ps) | Δ|S_dd11| (dB) | Δ|S_cd21| RMS (dB) | ΔZ_diff max (Ω) | Δσ_max |
|---|---:|---:|---:|---:|---:|
| `A` | +0.0000 | -0.0000 | -0.0000 | +0.000 | +5.00e-06 |
| `B` | +0.0024 | -0.0000 | +0.0000 | +0.002 | +4.89e-06 |
| `C` | +0.0011 | -0.0000 | +0.0000 | +0.000 | +4.92e-06 |
| `C_far` | +0.0001 | -0.0000 | -0.0000 | -0.003 | +5.02e-06 |
| `D` | +0.0025 | -0.0000 | +0.0000 | +0.001 | +4.88e-06 |
| `F` | +0.0017 | -0.0000 | -0.0000 | -0.029 | +4.94e-06 |
| `E` | +0.0038 | -0.0000 | +0.0000 | -0.003 | +4.93e-06 |

Note: `Δσ_max ≈ +5×10⁻⁶` occurs because our passivity check evaluates every frequency point including DC (`0 Hz`), whereas the published check table evaluated non-DC points starting at `10 MHz`.

## Independent 4-layer stackup and via/launch cases (coupled to D1 KiCadStackup)

- **Independent stackup (`independent_4l_er37_h100um`):** 4-layer `F.Cu / In1.Cu (GND) / In2.Cu (PWR) / B.Cu`, `h = 100 µm`, `Er = 3.7`, `tan_d = 0.004`, `w = 130 µm`, `gap = 130 µm` (`pitch = 260 µm`, Hammerstad–Jensen single-line `Z0 = 67.1 Ω`, `ε_eff = 2.773`, `5.554 ps/mm`, U-bend ΔL = `0.817 mm`, nominal skew = `4.54 ps`).
- **Via and launch transition cases:**
  - `paired_via_fcu_to_bcu_with_return_vias` (paired_via_transition): Symmetric F.Cu -> B.Cu differential paired through-vias (500 um pad, 250 um drill, 1000 um pair pitch, 700 um anti-pad on In1.Cu/In2.Cu) flanked by two symmetric GND return vias at 650 um offset connecting In1.Cu and In2.Cu.
  - `paired_via_fcu_to_bcu_no_return_vias` (paired_via_transition_control): Control identical to paired_via_fcu_to_bcu_with_return_vias except GND stitching return vias are omitted, isolating return-path loop inductance and cavity resonance.
  - `asymmetric_pad_launch_untuned` (asymmetric_pad_launch): SMD connector/BGA launch on F.Cu where P exits straight and N takes a 45-degree dog-leg escape (+350 um excess length on N, ~1.9 ps nominal skew) before coupling.
  - `asymmetric_pad_launch_sparse_local` (asymmetric_pad_launch_tuned): Same +350 um asymmetric pad launch compensated immediately adjacent to the launch with a single local sparse excursion on P.
  - `asymmetric_pad_launch_remote_far_end` (asymmetric_pad_launch_remote_control): Control compensating the +350 um launch mismatch at the far load end (20 mm away) instead of locally, testing whether remote phase-drift penalty repeats for pad launches.

Analytical MTL synthetic sanity checks (passive/reciprocal pipeline check only — **not** 3D EM field solutions):

| Synthetic case | Port conv. | Quality | |S_dd11| max (dB) | Z_diff min–max (Ω) | Skew 50 ps (ps) |
|---|---|---|---:|---:|---:|
| `independent_4l_straight_mtl_synthetic` | `1-2/3-4` | PASS | -40.1 | 100.0–101.0 | 0.00 |
| `independent_4l_untuned_bend_mtl_synthetic` | `1-2/3-4` | PASS | -40.1 | 100.0–101.0 | 4.62 |
| `paired_via_with_return_vias_mtl_synthetic` | `1-3/2-4` | PASS | -9.2 | 88.4–101.1 | 0.00 |
| `asymmetric_pad_launch_untuned_mtl_synthetic` | `1-2/3-4` | PASS | -18.0 | 95.1–101.0 | 1.98 |

## FieldCraft independent solver status and Variant A control specification

- Checked **2026-12-13**: latest stable release `v0.10.1` (2026-12-09T17:31:12Z), latest nightly `v0.10.1-nightly.20261211.308.1` (2026-12-11T23:07:41Z).
- **Can solve driven 4-port PCB differential pair today:** **False**.
- Verified blockers preventing an independent FieldCraft PCB sweep today:
  - `homogeneous_te10_ports_only` (crates/solver/src/driven.rs, docs/rfc/0001-phase3-driven.md): waveguide_port requires a rectangular boundary face backed by a single homogeneous medium and projects onto closed-form hollow-waveguide TE10 only. A 2D port eigensolver for inhomogeneous microstrip air+dielectric cross-sections and coupled quasi-TEM even/odd modes is not yet implemented.
  - `no_lumped_ports` (docs/rfc/0001-phase3-driven.md section 2, crates/solver/src/driven.rs): Lumped 50 ohm ports (RFC 0001 section 3.6 model.port.create) are not yet implemented; driven steps only accept homogeneous waveguide ports or open-space Hertzian dipole / plane-wave excitations (which cannot be combined with ports).
  - `no_50_ohm_renormalization_or_touchstone_export` (tangency-labs/fieldcraft PR #1443): results.sparameters currently refuses Touchstone export (path/format) with 'not supported yet' because waveguide-mode S-parameters are normalized to each port's mode wave impedance rather than renormalized to a 50 ohm reference.
  - `pml_vacuum_only` (crates/solver/src/driven.rs): Matched-layer (PML) boundaries currently require a vacuum medium, whereas a microstrip PCB domain has dielectric substrate plus air extending to the lateral walls.
- **Ready-to-run control specification (`fieldcraft_control_variant_a_straight`):** stored in `validation.json` matching Variant A's stackup (`h=200 µm, Er=4.3, tan_d=0.02@5GHz, t_cu=35 µm`), pair geometry (`w=250 µm, pitch=508 µm, L=29.510 mm`), 4 single-ended 50 Ω ports (`1-2/3-4`), frequency sweep (`0.1–30 GHz`), mesh refinement levels (`60 / 40 / 27 µm`), and acceptance gates.

## Surrogate-model readiness gate (for Plan item 60 / Step D5)

- `justified_for_item_60_topology_selection`: **True**
- `requires_independent_second_solver_cross_check`: **True** (`blocked_on_fieldcraft_pcb_ports`)
- `hardware_calibrated`: **False** (`hardware_accuracy_claim_withheld: True`)
- Rationale: Published meander ranking and Pareto trade-off reproduced within Roache GCI mesh uncertainty from raw four-port S-parameters; cheap topology-selection heuristics for item 60 may use this relative ranking on similar microstrip/stripline geometries, while absolute hardware accuracy remains uncalibrated until VNA coupons and an independent second field solver verify the predictions.
