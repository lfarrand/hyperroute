# Step D5 / Plan item 60: Local differential-pair skew tuning against impedance and area budgets

> **Scope & claim boundary.** All effective-skew efficiencies ($\eta$), mode-conversion ($|S_{cd21}|$ RMS) proxies, differential return-loss ($|S_{dd11}|$ max) proxies, and impedance estimates in this report are analytical or grounded in Step D4's simulated openEMS Copperhead meander ranking (`A < F [broad] < C [sparse] < C_far [remote] < D [dense] < B [untuned]`, PR #163). `hardware_calibrated = false` and `hardware_accuracy_claim_withheld = true`: no physical test coupon has been fabricated or measured on a calibrated VNA with IEEE Std 370 fixture de-embedding. All field-model heuristics stay strictly outside A* search.

## Verification summary

- **Implementation:** `include/kr/diff_pair_tuner.hpp`, `src/diff_pair_tuner.cpp`, `tests/test_diff_pair_tuner.cpp`.
- **Native KiCad verification:** KiCad **10.0.8** (`kicad-cli pcb drc --format json --severity-all` and `pcbnew` connectivity/lock check) on 18 generated native `.kicad_pcb` boards (baselines, selected outputs, all 4 meander candidates, cleanup preserved vs stripped control, and keepout shift).
  - **New KiCad DRC violations:** **0** on every board (baseline synthetic boards carry only the 3 fixed non-copper warnings `isolated_copper` on the floating reference plane and `lib_footprint_issues` for the synthetic footprint library; zero copper clearance, width, edge, keepout, or short violations).
  - **Unconnected items (`kicad-cli` and `pcbnew`):** **0** on every board.
- **Unit tests & coverage:**
  - `kr_tests "[diff_pair_tuner],[diff_pair_inspector],[diff_pair],[kicad_pcb],[golden]"`: **37 test cases, 1,158 assertions passed**.
  - LLVM source-based coverage (`src/diff_pair_tuner.cpp`): **95.42% line coverage** (1,688 / 1,769 lines), **98.04% function coverage**, **89.96% region coverage**.
  - `tests/python/test_briefs.py` (43 tests), `tests/python/test_corpus_krt.py` (22 tests), `tests/python/test_checks.py`, `tests/python/test_tools.py`, `tools/check_options.py`, and `tools/check_version.py --sources`: all passed.
- **Ordinary DSN/SES routing & 29-board invariance:** Zero changes to `src/router*.cpp`, `src/smooth.cpp`, `src/verify.cpp`, `src/cli.cpp`, or `kicad_plugin/`. All `[golden]` session hashes are unchanged.

## Scenario 1: In-budget pair left byte-identically untouched

4-layer microstrip pair (`h = 200 µm`, $\varepsilon_r = 4.3$, $t = 35\;\mu\text{m}$, $w = 0.30\;\text{mm}$, $\text{gap} = 0.20\;\text{mm}$, $Z_{\text{diff}} = 92.18..112.94\;\Omega$ inside $100 \pm 15\;\Omega$) with initial skew `0.0199 mm` (`0.1154 ps`) against budgets `0.10 mm` / `1.0 ps`.

| Measure | Baseline | After tuner |
|---|---|---|
| Selected candidate | — | `no_change` (`in_budget_untouched = true`) |
| Board SHA-256 identical | — | **True** (`8a7a826790a0...`) |
| `KiCadEditSet` empty | — | **True** |
| KiCad 10.0.8 new DRC violations / unconnected | 0 / 0 | **0 / 0** |

## Scenario 2: Local sparse excursion wins in less area than broad trombone (with dense & remote controls)

Same 4-layer stackup with `+0.7001 mm` (`+4.0891 ps`) asymmetric launch skew on `DP_P` (so `DP_N` arrives earlier). Budgets: length skew $\le 0.05\;\text{mm}$, delay & D4 EM-effective skew $\le 2.0\;\text{ps}$, impedance $100 \pm 15\;\Omega$, area $\le 10.0\;\text{mm}^2$.

| Candidate | Role | Selected | Legal | Area ($\text{mm}^2$) | Dist. from onset (mm) | Geom. skew (mm) | Peak local skew (ps) | $\eta$ | EM-eff. skew $\pm$ unc. (ps) | $|S_{cd21}|$ RMS (dB) | $|S_{dd11}|$ max (dB) | KiCad new DRC / unconn |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `no_change` | baseline (`B`) | No | No | 0.000 | 0.00 | +0.7001 | 4.089 | 0.000 | 4.089 ± 0.206 | -17.35 | -18.30 | 0 / 0 |
| **`local_sparse`** | **primary (`C`)** | **Yes** | **Yes** | **2.508** | **0.80** | **-0.0118** | **0.069** | **0.620** | **1.597 ± 0.246** | **-25.49** | **-16.99** | **0 / 0** |
| `broad_trombone` | primary (`F`) | No | Yes | 3.539 | 3.80 | -0.0118 | 4.089 | 0.765 | 1.014 ± 0.246 | -29.43 | -15.96 | 0 / 0 |
| `remote_meander` | control (`C_far`) | No | Yes | 2.508 | 27.68 | -0.0118 | 4.089 | 0.535 | 1.938 ± 0.246 | -23.43 | -16.99 | 0 / 0 |
| `dense_meander` | control (`D`) | No | No | 1.347 | 3.80 | -0.0116 | 4.089 | 0.445 | 2.300 ± 0.279 | -22.33 | -17.18 | 0 / 0 |

Key observations:
- `local_sparse` meets every budget in **29.1% less excursion area** than `broad_trombone` (`2.508` vs `3.539 mm²`), with cleaner return-loss proxy (`-16.99` vs `-15.96 dB`) and shorter uncoupled run (`3.63` vs `4.83 mm`).
- Step D4's validated Copperhead ranking is preserved monotonically across all 5 candidates:
  `broad_trombone (1.014 ps, -29.43 dB) < local_sparse (1.597 ps, -25.49 dB) < remote_meander (1.938 ps, -23.43 dB) < dense_meander (2.300 ps, -22.33 dB) < no_change (4.089 ps, -17.35 dB)`.
- `dense_meander` fails the 2.0 ps EM-effective skew budget (`2.300 ps`, $\eta = 0.445$); `remote_meander` leaves the pair skewed across `27.68 mm` (`peak_local_delay_skew = 4.089 ps` vs `0.069 ps` for `local_sparse`).

## Scenario 3: Cases where only `broad_trombone` meets skew

### 3a. Tight EM-effective skew and mode-conversion budget (Copperhead 9.23 ps scale)

Asymmetric launch deficit `-1.5801 mm` (`-9.2292 ps`, so `DP_P` arrives earlier) against tight budgets: EM-effective skew $\le 3.0\;\text{ps}$ and $|S_{cd21}| \le -20.0\;\text{dB}$.

| Candidate | Role | Selected | Legal | $\eta$ | EM-eff. skew $\pm$ unc. (ps) | $|S_{cd21}|$ RMS (dB) | Failure reasons |
|---|---|---|---:|---:|---:|---:|---|
| `no_change` | baseline | No | No | 0.000 | 9.229 ± 0.464 | -10.39 | Exceeds length, delay, EM-effective skew, and mode-conversion limits |
| `local_sparse` | primary | No | No | 0.650 | 3.332 ± 0.555 | -19.12 | EM-effective skew 3.332 > 3.0 ps; $|S_{cd21}|$ -19.12 > -20.0 dB |
| **`broad_trombone`** | **primary** | **Yes** | **Yes** | **0.770** | **2.243 ± 0.555** | **-22.54** | **None (0 new KiCad DRC, 0 unconnected, 7 locked segments)** |
| `remote_meander` | control | No | No | 0.577 | 3.992 ± 0.555 | -17.11 | EM-effective skew 3.992 > 3.0 ps; $|S_{cd21}|$ -17.11 > -20.0 dB |
| `dense_meander` | control | No | No | 0.445 | 5.192 ± 0.629 | -15.29 | EM-effective skew 5.192 > 3.0 ps; $|S_{cd21}|$ -15.29 > -20.0 dB |

### 3b. Large geometric skew deficit (`2.40 mm`) inside a short longitudinal span (`7.5 mm`)

With `sparse_max_amplitude_um = 900 µm` and `max_amplitude_um = 2800 µm`:
- `local_sparse` cannot fit `2.40 mm` of extra copper inside the `7.5 mm` span within its sparse amplitude and $3w$ spacing ceiling (`generated = false`).
- **`broad_trombone`** succeeds with a single 45°-chamfered vertical-riser trombone (`amplitude = 1.903 mm`, `span = 4.80 mm`, `added_length = 2.4001 mm`, final length mismatch `-0.0001 mm`, **0 new KiCad DRC violations, 0 unconnected**).

## Scenario 4: Cleanup preservation

Tuned board with 7 locked meander segments on `DP_N` plus an unlocked redundant jog on `DP_P`:

| Cleanup mode | Preserved locked segments | Simplified unlocked segments | Unlocked length removed (mm) | KiCad `pcbnew` locked tracks | KiCad new DRC / unconn |
|---|---:|---:|---:|---:|---|
| **`respect_locked_tuned_spans = true`** | **7 / 7** | **14** | **0.886** | **7** | **0 / 0** |
| Control (`respect_locked_tuned_spans = false`) | 0 / 7 | 22 | stripped both | 0 | 0 / 0 |

## Scenario 5: Native keepout avoidance & determinism

- Placing a native `F.Cu` keepout zone across `[7.5, 16.0] × [14.8, 18.0] mm` forces `local_sparse` to shift deterministically past the keepout (`distance_from_onset = 7.4 mm`, residual mismatch `0.0001 mm`, **0 new KiCad DRC violations, 0 unconnected**).
- Repeated calls to `tune_diff_pair_skew` produce byte-identical `.kicad_pcb` output and byte-identical versioned JSON (`schema_version = 1`).
- Full structured data is recorded in `results.json` in this directory.
